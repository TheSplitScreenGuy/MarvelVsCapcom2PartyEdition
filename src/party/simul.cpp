#include "simul.h"
#include "tourney.h"
#include "testkeys.h"
#include "monitors.h"
#include <windows.h>
#include <emmintrin.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>
#include <algorithm>
#include <unordered_set>
#include "cursor.h"
#include "game.h"
#include "gfx.h"
#include "overlay.h"
#include "selui.h"
#include "cardart.h"
#include "artrep.h"
#include "input.h"
#include "vsel.h"

namespace simul {
namespace {

void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char b[512];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(b);
}

constexpr size_t kMachBlockPtr  = 0x1B0;   // machine: MvC2 state block pointer (rollback snapshot region)
constexpr size_t kMachBlockSize = 0x1B8;   // machine: its size (0x33B18)

uint8_t* Mach() { return *reinterpret_cast<uint8_t**>(game::kMachinePtr); }
uint8_t* Block() { return *reinterpret_cast<uint8_t**>(Mach() + kMachBlockPtr); }
size_t   BlockSize() { return *reinterpret_cast<uint32_t*>(Mach() + kMachBlockSize); }
uint32_t* Cur()  { return reinterpret_cast<uint32_t*>(Mach() + game::kMachCur); }
uint32_t* Prev() { return reinterpret_cast<uint32_t*>(Mach() + game::kMachPrev); }

constexpr int kMaxMatches = 3;
int g_count = 2;   // matches running (2, or 3 when player 5 or 6 is connected at fork time)

// The collection's CPU-side palette colours (app+0xD8D04, 0x400 ARGB words): MvC2's FUN_140613390 only
// writes palettes that changed (-> FUN_140845670 -> FUN_14004D350), so this array carries over between
// frames and is per-match state too (else a super's flash in one match tints the same fighter in the other).
constexpr size_t kAppPalettes = 0xD8D04, kAppPalettesSize = 0x1000;

// The six fighters' loaded character files (graphics, frames, animations, boxes, pre-cached frames...):
// one 0x150000-byte area per fighter slot at arena + 0x8820000 (slot order P1a, P1b, P1c, P2a, P2b, P2c),
// arena = [machine+0]. Records point into it (+0x1A8..+0x220). Matches split before character select
// load different characters, so this area is per-match state too (swapped with the block).
constexpr size_t kFighterData = 0x8820000, kFighterDataSize = 6 * 0x150000;
// A load also writes MvC2 globals in the exe's data (byte diff over a fight load, arenadiff=1): per-slot
// character function tables (record +0x580 -> 0x142EED3B0 + slot * 0xF0; a stale one = null call crash)
// and more per-character tables between 0x142EE0608 and 0x142EEECCC. The whole page range is per-match.
constexpr uintptr_t kFnTables = 0x142EE0000;
constexpr size_t kFnTablesSize = 0xF000;
// The MvC2 globals page around the state pointer: team table pointer (0x142EDF628), pointers set at the
// fight load, the select's art upload requests (0x142EDF543 / 546, consumed by FUN_1406163E0)... Outside
// the block, so per match too (a cell still selecting must not see another cell's fight, nor upload its
// portraits), and saved with the select copy.
constexpr uintptr_t kGlobalsLo = 0x142EDF000, kGlobalsHi = 0x142EE0000;
constexpr size_t kGlobalsSize = kGlobalsHi - kGlobalsLo;
// The select's art staging in the emulated texture memory ([[0x142EF0AB0] + 8]): banners +0xDB0000 (per
// side 0x20000), +0xDD0000, portraits +0xDF0000 / +0xDF4800 (FUN_140616960 / FUN_140616730 copy the
// hovered character's art there, the upload request reads it a step later). Per match, like the requests.
constexpr size_t kStagingOff = 0xDB0000, kStagingSize = 0xDF9000 - 0xDB0000;
uint8_t* StagingArea() {
    __try {
        uintptr_t gfx = *reinterpret_cast<uintptr_t*>(0x142EF0AB0);
        uint8_t* vram = gfx ? *reinterpret_cast<uint8_t**>(gfx + 8) : nullptr;
        return vram ? vram + kStagingOff : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}
bool g_ownData = false;   // matches have their own fighter data (split at select)

// Select split (Simultaneous): every match runs the mod's party select for its pair. party.cpp provides
// the per-match step (context switch + select logic + routing + MvC2 step), the context switch itself
// (input remap + per-match instances of the select modules; -1 = off) and the overlay pass that follows a
// hidden match's render (selui + skins).
bool g_selSplit = false;
int  g_selSplitReq = 0;
void (*g_splitStep)(int) = nullptr;
void (*g_ctx)(int) = nullptr;
void (*g_extras)(int) = nullptr;
uint8_t* FighterData() { return *reinterpret_cast<uint8_t**>(Mach()) + kFighterData; }

// Texture separation: the app's texture table (id -> engine texture object, 0x1000 ids) and MvC2's
// per-id texture records in its graphics object are per match; hidden matches get cloned objects
// (CloneTextures) so uploads never cross matches.
constexpr size_t kTexTableOff = 0xD0500, kTexIds = 0x1000, kGfxRecSize = 0x18;
uint8_t* GfxRecs() { return *reinterpret_cast<uint8_t**>(0x142EF0AB0) + 0x1E00A0; }
std::vector<void*> g_liveTex(kTexIds);   // scratch for the draw thread

struct Match {
    std::vector<void*> tex;       // parked texture table
    std::vector<uint8_t> recs;    // parked MvC2 texture records
    std::vector<uint8_t> block;   // parked copy (stale while this match is live)
    std::vector<uint8_t> pal;     // parked app palette colours
    std::vector<uint8_t> fdata;   // parked fighter data (g_ownData)
    std::vector<uint8_t> fntab;   // parked per-slot character function tables (g_ownData)
    std::vector<uint8_t> globals; // parked MvC2 globals page (g_ownData; team table pointer, upload requests)
    std::vector<uint8_t> staging; // parked select art staging in the emulated texture memory (g_ownData)
    uint32_t cur[2] = {}, prev[2] = {};
};

bool  g_on = false;
int   g_live = 0;      // which match's state is in the game's block right now
int   g_shown = 0;     // match stepped last each frame (= drawn); in split view always match 0
Match g_m[kMaxMatches];
Match g_base;          // select split: the select screen at the split (for a follow-up match)
bool (*g_followUpFn)(const int*, const int*, int) = nullptr;
bool  g_f3 = false, g_f4 = false;
uint64_t g_frames = 0;

// ---- Split-screen rendering --------------------------------------------------------------------------
// Each frame the hidden match is stepped, then the raw MvC2 render callback records its draw commands
// (texture-queue tile ids moved up by kTileShift first so they don't overwrite the shown match's tiles);
// the commands are copied out here. The consumer FUN_140070940(app, ctx, rt) is detoured: it draws the
// live match, then swaps in the copied commands and draws again. FUN_140342BD0 (render-context viewport)
// is detoured to map the game's full rect into each match's cell; FUN_14033C5C0 (clear) loses its colour
// bits on the second draw so the first match isn't wiped.
constexpr uintptr_t kDrawJack   = 0x140070940;
constexpr uintptr_t kSetViewport = 0x140342BD0;
constexpr uintptr_t kClear      = 0x14033C5C0;
constexpr uint8_t kDrawPro[15]  = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x48, 0x08, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55};
constexpr uint8_t kVpPro[16]    = {0x40, 0x53, 0x56, 0x48, 0x83, 0xEC, 0x78, 0x8B, 0x81, 0x3C, 0x01, 0x00, 0x00, 0x48, 0x8B, 0xF2};
constexpr uint8_t kClearPro[14] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x55, 0x57, 0x41, 0x56};

constexpr size_t kCmdStart = 0xDBD08, kCmdWrite = 0xDBD20, kCmdBytes = 0xDBD28, kCmdCount = 0xDBD2C;
constexpr size_t kPalParity = 0xD8D00;
constexpr size_t kPalTable = 0xD8500;      // + idx*8 -> palette texture (256x1); idx = pal - 1 + parity*0x40
constexpr size_t kPalSnapshot = 0xD9D04;   // + parity*0x1000: colours last uploaded into that parity's set
constexpr uint32_t kTileLo = 0x10, kTileHi = 0x200;

// Match 3 (index 2) can't use the game's two palette sets (they alternate between the shown match and
// match 2), so it gets its own 0x40 palette textures + upload snapshot; they're put into the table only
// while its colours are uploaded (Capture) and while it is drawn.
void*   g_palTex[0x40] = {};
uint8_t g_palSnap[0x1000];

using DrawJackFn = void (*)(uintptr_t app, uintptr_t ctx, uintptr_t rt);
using SetViewportFn = void (*)(uintptr_t ctx, int* rect);
using ClearFn = void (*)(uintptr_t ctx, uint32_t flags, const void* color, float depth, uint64_t stencil);
DrawJackFn    g_drawOrig = nullptr;
SetViewportFn g_vpOrig = nullptr;
ClearFn       g_clearOrig = nullptr;
void        (*g_rawRender)() = nullptr;

enum class View { Split, Only };   // Only = just match g_shown, full size
View g_view = View::Split;
int  g_layout = 2;      // 0 side by side, 1 stacked, 2 grid (3 matches: 2 on top, 1 centred below)
bool g_letterbox = true;

struct Captured {
    std::vector<uint8_t> bytes;
    int count = 0;
    int parity = 0;
    bool ownSet = false;   // drawn with the extra palette set (the second hidden match of the frame)
    bool valid = false;
};
volatile int g_drawCell = 0;   // cell of the match the real render records (set by Frame)
Captured g_cap[kMaxMatches];  // hidden matches' commands for this frame (index 0 = shown, unused)
SRWLOCK  g_capLock = SRWLOCK_INIT;

// Viewport mapping while drawing a match into its cell.
bool g_mapOn = false, g_second = false;
int  g_full[4], g_cell[4];
int  g_lastReq[4];
bool g_haveReq = false;
int  g_rtRect[4];
int  g_logRects = 0;
int g_labelPlayers[kMaxMatches][2] = {{0, 1}, {2, 3}, {4, 5}};   // players (0..5) on the left / right side (SetCellPlayers)
bool (*g_roundOver)(const int*, const int*, const int*, int) = nullptr;   // knockout tournament (SetRoundHooks)
void (*g_roundGo)() = nullptr;
void (*g_fightOver)(int, int, int, int) = nullptr;   // One at a Time (SetRoundHooks)
bool (*g_staleFn)() = nullptr;
// Tournament, One at a Time (TheSplitScreenGuy 2026-12-29): all cells of the round load as always, then only one is stepped and
// shown, full screen; the others wait at their first fight frame. g_seqAt = that cell, -1 = everybody still in the select.
int g_seqAt = -1;
bool g_seqCard = false;    // between two fights: the card is up, nothing is stepped

uintptr_t App() { return *reinterpret_cast<uintptr_t*>(game::kAppPtr); }

void* Detour(uintptr_t at, const uint8_t* prologue, size_t len, void* to) {
    uint8_t* fn = reinterpret_cast<uint8_t*>(at);
    if (len < 14 || memcmp(fn, prologue, len) != 0) return nullptr;
    uint8_t* tr = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tr) return nullptr;
    memcpy(tr, prologue, len);
    tr[len] = 0xFF; tr[len + 1] = 0x25; memset(tr + len + 2, 0, 4);
    uintptr_t back = at + len;
    memcpy(tr + len + 6, &back, 8);
    uint8_t patch[32] = {0xFF, 0x25, 0, 0, 0, 0};
    uintptr_t dst = reinterpret_cast<uintptr_t>(to);
    memcpy(patch + 6, &dst, 8);
    for (size_t i = 14; i < len; i++) patch[i] = 0x90;
    DWORD old;
    if (!VirtualProtect(fn, len, PAGE_EXECUTE_READWRITE, &old)) return nullptr;
    memcpy(fn, patch, len);
    VirtualProtect(fn, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, len);
    return tr;
}

// Cell of match i (of n) inside the full game rect f (x0, y0, x1, y1).
void CellRect(const int* f, int i, int n, int* out) {
    int fw = f[2] - f[0], fh = f[3] - f[1];
    int cx0, cy0, cw, ch;
    int layout = (g_layout == 2 && n < 3) ? 0 : g_layout;   // grid with 2 matches = side by side
    bool letterbox = g_letterbox;
    if (g_roundOver) { layout = n < 2 ? 0 : 2; letterbox = true; }   // tournament: the bottom corners stay free for its panels
    if (layout == 2) {
        // 2 on top, 1 centred below; letterbox = each 4:3 at half size, stretch = top row full width each half.
        cw = fw / 2; ch = fh / 2;
        if (i < 2) { cx0 = f[0] + i * cw; cy0 = f[1]; }
        else       { cx0 = f[0] + (fw - cw) / 2; cy0 = f[1] + ch; }
        if (!letterbox && i == 2) { cx0 = f[0]; cw = fw; }
    } else if (layout == 0) {
        cw = fw / n; ch = letterbox ? fh / n : fh; cx0 = f[0] + i * cw; cy0 = f[1] + (fh - ch) / 2;
    } else {
        ch = fh / n; cw = letterbox ? fw / n : fw; cy0 = f[1] + i * ch; cx0 = f[0] + (fw - cw) / 2;
    }
    out[0] = cx0; out[1] = cy0; out[2] = cx0 + cw; out[3] = cy0 + ch;
}

// Where each match is drawn (set by Frame each frame on the game thread, read by the draw thread): a rect
// normalised to the game rect (0..1). Finished cells can be dropped so the running ones get the room
// (party.ini [simul] collapse; after collapseDelay seconds of countdown on their results card), and the team
// result is one full view. With collapseAnim the rects ease to their new place and a dropped cell shrinks
// away to its centre instead of jumping.
bool g_collapse = true;
int g_collapseDelay = 10;       // seconds the results card stays (with a countdown) before the cell goes
bool g_collapseAnim = true;
float g_rn[kMaxMatches][4];     // current rect per match (x0, y0, x1, y1), normalised
volatile LONG g_rv[kMaxMatches] = {0, 0, 0};   // match is on screen
bool g_layoutReset = true;      // next layout snaps straight to its targets
// CellRect on the unit square (same layouts).
void CellRectN(int s, int n, float* out) {
    constexpr int kU = 1 << 20;
    const int unit[4] = {0, 0, kU, kU};
    int r[4];
    CellRect(unit, s, n, r);
    for (int k = 0; k < 4; k++) out[k] = float(r[k]) / float(kU);
}
bool SlotRect(int i, int* out) {
    if (i < 0 || i >= kMaxMatches || !g_rv[i]) return false;
    float fw = float(g_full[2] - g_full[0]), fh = float(g_full[3] - g_full[1]);
    out[0] = g_full[0] + int(g_rn[i][0] * fw + 0.5f);
    out[1] = g_full[1] + int(g_rn[i][1] * fh + 0.5f);
    out[2] = g_full[0] + int(g_rn[i][2] * fw + 0.5f);
    out[3] = g_full[1] + int(g_rn[i][3] * fh + 0.5f);
    return out[2] - out[0] >= 2 && out[3] - out[1] >= 2;
}
bool SlotVisible(int i) { return i >= 0 && i < kMaxMatches && g_rv[i]; }
// Moves the rects toward their targets (present[k] = match k belongs on screen at tgt[k]).
void UpdateRects(const float (*tgt)[4], const bool* present) {
    const float ease = (g_collapseAnim && !g_layoutReset) ? 0.16f : 1.f;   // ~0.4 s to settle at 60 fps
    for (int k = 0; k < kMaxMatches; k++) {
        float* c = g_rn[k];
        if (present[k]) {
            if (!g_rv[k] || ease >= 1.f) memcpy(c, tgt[k], sizeof(g_rn[k]));
            else for (int j = 0; j < 4; j++) c[j] += (tgt[k][j] - c[j]) * ease;
            g_rv[k] = 1;
        } else if (g_rv[k] && ease < 1.f) {
            // Shrink to its centre, then gone.
            float cx = (c[0] + c[2]) / 2, cy = (c[1] + c[3]) / 2;
            float t[4] = {cx, cy, cx, cy};
            for (int j = 0; j < 4; j++) c[j] += (t[j] - c[j]) * ease;
            if (c[2] - c[0] < 0.01f || c[3] - c[1] < 0.01f) g_rv[k] = 0;
        } else {
            g_rv[k] = 0;
        }
    }
    g_layoutReset = false;
}

int g_trace = 0;     // Ctrl+F4 (running): log every viewport / clear / draw call for a couple of frames
// Debug variants (Ctrl+F3 cycles): 0 normal, 1 first match unmapped, 2 no second draw, 3 no viewport restore.
int g_dbg = 0;
volatile LONG g_drawing = 0;   // the draw thread is inside FUN_140070940
int g_overlaps = 0;
uintptr_t g_mapCtx = 0;
DWORD g_mapThread = 0;
const char* Phase() { return g_second ? "draw2" : g_mapOn ? "draw1" : "other"; }

// 2 monitors (2026-12-16): the game only records its drawing; the D3D calls come later on its render thread, all
// three matches inside one bind of the render target. To tell the render thread where one match's picture is finished,
// DrawPerMonitor records a "marker" after each second-screen match: a clear of one pixel at (7 + 2k, 7), k = the
// match's place in this frame's plan. A viewport alone never reaches D3D (the game sets it only for a draw), so the
// marker is a clear - a draw. The pixels are in the target's unused corner, outside the game picture (384,32 ..).
// shaderfx sees the 1x1 viewport among the D3D calls and monitors.cpp copies the target there.
bool g_perMon = false;   // DrawPerMonitor is drawing (draw thread)
uint32_t g_colorClearFlags = 0;   // the colour bits of the game's own clears (seen in HookClear)
void EmitMarker(uintptr_t ctx, int k) {
    int m[4] = {7 + 2 * k, 7, 8 + 2 * k, 8};
    g_vpOrig(ctx, m);
    static const float black[8] = {};
    g_clearOrig(ctx, g_colorClearFlags ? g_colorClearFlags : 1u, black, 1.f, 0);
    int r[4]; memcpy(r, g_full, sizeof(r));
    g_vpOrig(ctx, r);
}
void HookSetViewport(uintptr_t ctx, int* r) {
    if (g_trace > 0)
        Logf("trace vp [%s] ctx %p %d,%d,%d,%d cached %d,%d,%d,%d", Phase(), (void*)ctx, r[0], r[1], r[2], r[3],
             *reinterpret_cast<int*>(ctx + 0x134), *reinterpret_cast<int*>(ctx + 0x138),
             *reinterpret_cast<int*>(ctx + 0x13C), *reinterpret_cast<int*>(ctx + 0x140));
    if (!g_mapOn || ctx != g_mapCtx || GetCurrentThreadId() != g_mapThread) { g_vpOrig(ctx, r); return; }
    memcpy(g_lastReq, r, sizeof(g_lastReq)); g_haveReq = true;
    if (!g_second && g_dbg == 1) { g_vpOrig(ctx, r); return; }   // debug: first match unmapped
    double sx = double(g_cell[2] - g_cell[0]) / double(g_full[2] - g_full[0]);
    double sy = double(g_cell[3] - g_cell[1]) / double(g_full[3] - g_full[1]);
    int m[4] = {
        g_cell[0] + int((r[0] - g_full[0]) * sx + 0.5), g_cell[1] + int((r[1] - g_full[1]) * sy + 0.5),
        g_cell[0] + int((r[2] - g_full[0]) * sx + 0.5), g_cell[1] + int((r[3] - g_full[1]) * sy + 0.5)};
    if (g_logRects > 0) { g_logRects--; Logf("simul: viewport %d,%d,%d,%d -> %d,%d,%d,%d", r[0], r[1], r[2], r[3], m[0], m[1], m[2], m[3]); }
    g_vpOrig(ctx, m);
}

void HookClear(uintptr_t ctx, uint32_t flags, const void* color, float depth, uint64_t stencil) {
    if (flags & 0xF) g_colorClearFlags = flags & 0xF;
    if (g_trace > 0) Logf("trace clear [%s] ctx %p flags 0x%X", Phase(), (void*)ctx, flags);
    if (g_second) {
        flags &= ~0xFu;               // keep depth/stencil clears, never clear the first match's colours
        if (!flags) return;
    }
    if (g_mapOn && !g_second && (flags & 0xF) && ctx == g_mapCtx && GetCurrentThreadId() == g_mapThread) {
        // The clear only covers the current viewport: clear the whole target first so the bands around
        // the cells don't keep old frames, then go back to the cell.
        g_vpOrig(ctx, g_rtRect);
        g_clearOrig(ctx, flags, color, depth, stencil);
        if (g_haveReq) HookSetViewport(ctx, g_lastReq);
        return;
    }
    g_clearOrig(ctx, flags, color, depth, stencil);
    if (g_perMon) monitors::NoteTarget();
}

DWORD g_drawThread = 0;
bool g_renderOk = false;
void HookDrawJackInner(uintptr_t app, uintptr_t ctx, uintptr_t rt);
// The renderer's per-frame arenas ([0x142EBD8F0], 2026-12-08 RE; FUN_1402b22d0 builds it, FUN_1402b9100 resets them
// each frame): vertices (used +0x867958 / size +0x867950, FUN_1402b37e0), indices (+0x86795C / +0x867954) and draw
// records (+0x678E8 / +0x678EC, FUN_1402b3780). Each counter is bumped atomically even when the allocation fails, so
// used > size after a draw = that frame lost draws. Logged every 10 s when anything ran past 75 %.
struct ArenaStat { uint32_t peak = 0, cap = 0, over = 0; };
ArenaStat g_arena[3];
DWORD g_arenaLogAt = 0;
void ArenaSample() {
    static const uint32_t kUsed[3] = {0x867958, 0x86795C, 0x678E8}, kCap[3] = {0x867950, 0x867954, 0x678EC};
    __try {
        uintptr_t r = *reinterpret_cast<uintptr_t*>(0x142EBD8F0);
        if (!r) return;
        for (int k = 0; k < 3; k++) {
            const uint32_t u = *reinterpret_cast<uint32_t*>(r + kUsed[k]), c = *reinterpret_cast<uint32_t*>(r + kCap[k]);
            ArenaStat& a = g_arena[k];
            a.cap = c;
            if (u > a.peak) a.peak = u;
            if (u > c) a.over++;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    const DWORD now = GetTickCount();
    if (now - g_arenaLogAt < 10000) return;
    g_arenaLogAt = now;
    bool busy = false;
    for (const ArenaStat& a : g_arena) busy |= a.over > 0 || (a.cap && a.peak > a.cap / 4 * 3);
    if (busy)
        Logf("arena: vertices %u of %u KB (%u over), indices %u of %u KB (%u over), draw records %u of %u KB (%u over)",
             g_arena[0].peak / 1024, g_arena[0].cap / 1024, g_arena[0].over, g_arena[1].peak / 1024, g_arena[1].cap / 1024,
             g_arena[1].over, g_arena[2].peak / 1024, g_arena[2].cap / 1024, g_arena[2].over);
    for (ArenaStat& a : g_arena) a = ArenaStat{};
}
// ---- growing the vertex arena at run time (2026-12-08) --------------------------------------------------------
// The size is fixed at startup (FUN_1402b22d0's vertex size 0x200000) and patching that code before the renderer is
// built trips the game's startup integrity check, so the arena is grown afterwards, from the game thread (OnStep runs
// inside FUN_140055d40's frame, between FUN_1402b3a10's map of buffer cnt%3 and FUN_1402b6a50's unmap):
//   - the 3 buffer objects at +0x867910 (cnt = +0x678C4): +0x18 kind, +0x1C size, +0x20 CPU scratch while mapped
//     (allocated at map with the object's size, uploaded whole with UpdateSubresource and freed at unmap),
//     +0x30 ID3D11Buffer, +0x38 staging. Buffer (cnt+1)%3 is neither being filled (cnt%3) nor drawn (the render
//     thread is on cnt-1): its GPU buffer is remade bigger with the game's own FUN_1403713d0(obj, size, 0), one
//     object a frame, the old ID3D11Buffer released.
//   - once all three are big, the arena size +0x867950 goes from 0x200000 to the new size. The render thread lowers
//     it by 0x20000 and puts it back every frame (FUN_1402b9100, not atomic), so the write can be lost (retried) or
//     land in that window (size + 0x20000): the buffers are made 0x40000 bigger than the size, so either way fits.
// party.ini [gfx] vertexArenaMB (default 6; <= 2 = the game's own 2 MB). Without that line a Simultaneous game grows it to
// 8 MB (2026-12-24: three matches on Hostile Takeover on 2 monitors ran past 6 MB); not from the start, as the whole
// buffer is uploaded every frame.
constexpr uint32_t kArenaGameSize = 0x200000;
int g_arenaWant = -1;          // bytes (0 = off), from party.ini on the first call
bool g_arenaDone = false, g_arenaFailLogged = false;
int g_arenaMade = 0;
uint32_t g_arenaRest = kArenaGameSize;   // the size it rests at now
bool g_arenaIni = false, g_arenaSimul = false;
using MakeBufFn = void (*)(uintptr_t obj, uint32_t size, uintptr_t init);
// 0 = waiting / nothing this frame, 1 = remade one buffer, 2 = all big + size raised, -1 = can't (logged once)
int GrowArenaStep(uint32_t want) {
    __try {
        const uintptr_t r = *reinterpret_cast<uintptr_t*>(0x142EBD8F0);
        if (!r) return 0;
        const uintptr_t mapped = *reinterpret_cast<uintptr_t*>(r + 0x867940);
        if (!mapped) return 0;   // not inside a frame
        const uint32_t cnt = *reinterpret_cast<uint32_t*>(r + 0x678C4);
        auto obj = [&](uint32_t k) { return *reinterpret_cast<uintptr_t*>(r + 0x867910 + size_t(k % 3) * 8); };
        const uintptr_t cur = obj(cnt);
        if (!cur || *reinterpret_cast<uintptr_t*>(cur + 0x20) != mapped) return -1;   // not the CPU-scratch path
        const uint32_t bufSize = want + 0x40000;
        const uintptr_t next = obj(cnt + 1);
        if (!next) return -1;
        if (*reinterpret_cast<uint32_t*>(next + 0x1C) < bufSize) {
            if (*reinterpret_cast<uintptr_t*>(next + 0x20) || *reinterpret_cast<uintptr_t*>(next + 0x38)) return 0;   // busy
            IUnknown* old = *reinterpret_cast<IUnknown**>(next + 0x30);
            const uint32_t oldSize = *reinterpret_cast<uint32_t*>(next + 0x1C);
            reinterpret_cast<MakeBufFn>(0x1403713D0)(next, bufSize, 0);
            IUnknown* made = *reinterpret_cast<IUnknown**>(next + 0x30);
            if (!made || made == old) {   // CreateBuffer failed: put the old one back
                *reinterpret_cast<IUnknown**>(next + 0x30) = old;
                *reinterpret_cast<uint32_t*>(next + 0x1C) = oldSize;
                return -1;
            }
            if (old) old->Release();
            return 1;
        }
        for (uint32_t k = 0; k < 3; k++)
            if (!obj(k) || *reinterpret_cast<uint32_t*>(obj(k) + 0x1C) < bufSize) return 0;   // the others first
        volatile LONG* size = reinterpret_cast<volatile LONG*>(r + 0x867950);
        if (uint32_t(*size) >= want) return 2;
        InterlockedCompareExchange(size, LONG(want), LONG(g_arenaRest));   // (only from its resting value)
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// The renderer is the whole collection's: another game's frames (or a Simultaneous match that was quit) pass straight
// through, whatever a Party Edition session left on (2026-12-24).
bool Mvc2Loaded() {
    __try {
        const uint8_t* m = Mach();
        return m && *reinterpret_cast<const int*>(m + game::kMachGameId) == game::kGameIdMvc2;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void HookDrawJack(uintptr_t app, uintptr_t ctx, uintptr_t rt) {
    if (!Mvc2Loaded()) { g_drawOrig(app, ctx, rt); return; }
    InterlockedExchange(&g_drawing, 1);
    HookDrawJackInner(app, ctx, rt);
    InterlockedExchange(&g_drawing, 0);
    ArenaSample();
}
void (*g_drawFilter)() = nullptr;   // party.cpp (Hero Clash zoom): edits the commands right before they are drawn
CmdRewrite g_rewrite = nullptr;     // shadow.cpp: rebuilds the commands into its own buffer before a draw
void (*g_snapFn)(int, bool) = nullptr;
std::vector<uint8_t> g_rwBuf[kMaxMatches + 1];   // draw thread: rewritten commands per slot
// Draws the commands currently in the global app's buffer; with a rewrite hook they are rebuilt into
// g_rwBuf[slot] first and the buffer pointers point at the copy for this draw (the game's buffer is left as
// it is, so a frame drawn twice is rebuilt from the same original).
void DrawCmds(uintptr_t app, uintptr_t ctx, uintptr_t rt, int slot) {
    uintptr_t ga = App();
    if (!g_rewrite || !ga || slot < 0 || slot > kMaxMatches) { g_drawOrig(app, ctx, rt); return; }
    auto& start = *reinterpret_cast<uint8_t**>(ga + kCmdStart);
    auto& wr = *reinterpret_cast<uint8_t**>(ga + kCmdWrite);
    auto& bytes = *reinterpret_cast<int*>(ga + kCmdBytes);
    auto& count = *reinterpret_cast<int*>(ga + kCmdCount);
    int nb = 0, nc = 0;
    if (!start || !g_rewrite(start, bytes, count, slot, g_rwBuf[slot], nb, nc)) { g_drawOrig(app, ctx, rt); return; }
    uint8_t* s0 = start; uint8_t* w0 = wr; int b0 = bytes, c0 = count;
    start = g_rwBuf[slot].data(); wr = start + nb; bytes = nb; count = nc;
    g_drawOrig(app, ctx, rt);
    start = s0; wr = w0; bytes = b0; count = c0;
}
// Replays match i's captured commands with its own palettes / textures, drawn the way the game draws its own frame
// (no viewport mapping, its own clears): 2-monitor mode.
void ReplayFull(uintptr_t app, uintptr_t ctx, uintptr_t rt, int i) {
    uintptr_t ga = App();
    Captured& c = g_cap[i];
    if (!ga || !c.valid || c.count <= 0) return;
    auto& start = *reinterpret_cast<uint8_t**>(ga + kCmdStart);
    auto& wr = *reinterpret_cast<uint8_t**>(ga + kCmdWrite);
    auto& bytes = *reinterpret_cast<int*>(ga + kCmdBytes);
    auto& count = *reinterpret_cast<int*>(ga + kCmdCount);
    auto& parity = *reinterpret_cast<int*>(ga + kPalParity);
    auto* table = reinterpret_cast<void**>(ga + kPalTable);
    uint8_t* s0 = start; uint8_t* w0 = wr; int b0 = bytes, c0 = count, p0 = parity;
    void* savedTab[0x40];
    const bool ownSet = c.ownSet;
    start = c.bytes.data(); wr = start + c.bytes.size();
    bytes = static_cast<int>(c.bytes.size()); count = c.count;
    if (ownSet) { parity = 0; memcpy(savedTab, table, sizeof(savedTab)); memcpy(table, g_palTex, sizeof(savedTab)); }
    else parity = c.parity;
    auto* texTab = reinterpret_cast<void**>(ga + kTexTableOff);
    const bool ownTex = g_m[i].tex.size() == kTexIds && g_live != i;
    if (ownTex) { memcpy(g_liveTex.data(), texTab, kTexIds * sizeof(void*)); memcpy(texTab, g_m[i].tex.data(), kTexIds * sizeof(void*)); }
    DrawCmds(app, ctx, rt, i);
    if (ownTex) memcpy(texTab, g_liveTex.data(), kTexIds * sizeof(void*));
    if (ownSet) memcpy(table, savedTab, sizeof(savedTab));
    start = s0; wr = w0; bytes = b0; count = c0; parity = p0;
}
// 2 monitors (monitors.h): every match is drawn full size, one after another; each second-screen match's picture is
// copied out right after its draw, and match 1 goes last so the game's own composite shows it on its monitor.
void DrawPerMonitor(uintptr_t app, uintptr_t ctx, uintptr_t rt) {
    const int live = g_drawCell;
    g_mapOn = false;
    g_perMon = true;
    // timing (frame-rate work, 2026-12-16): draw-thread ms per match draw and per frame, logged every 600 frames
    static LARGE_INTEGER qf{}; static double sumM[kMaxMatches] = {}, maxM[kMaxMatches] = {}, sumAll = 0, maxAll = 0, sumGap = 0, maxGap = 0;
    static int nT = 0; static LARGE_INTEGER lastEnd{};
    if (!qf.QuadPart) QueryPerformanceFrequency(&qf);
    LARGE_INTEGER t0, ta, tb; QueryPerformanceCounter(&t0);
    auto ms = [&](LARGE_INTEGER a, LARGE_INTEGER b) { return double(b.QuadPart - a.QuadPart) * 1000.0 / double(qf.QuadPart); };
    auto note = [&](int i, double v) { if (i >= 0 && i < kMaxMatches) { sumM[i] += v; if (v > maxM[i]) maxM[i] = v; } };
    AcquireSRWLockExclusive(&g_capLock);
    int drawn = 0;
    for (int i = 1; i < g_count; i++) {
        const bool can = i == live || (g_cap[i].valid && g_cap[i].count > 0);
        if (!can) continue;
        QueryPerformanceCounter(&ta);
        if (i == live) DrawCmds(app, ctx, rt, kMaxMatches);
        else ReplayFull(app, ctx, rt, i);
        QueryPerformanceCounter(&tb); note(i, ms(ta, tb));
        EmitMarker(ctx, drawn++);   // (its picture is finished here: copied at this marker)
        monitors::CopyMatch(i, g_full, ctx);   // (notes it in this frame's plan)
    }
    QueryPerformanceCounter(&ta);
    if (live == 0 || !(g_cap[0].valid && g_cap[0].count > 0)) DrawCmds(app, ctx, rt, kMaxMatches);
    else ReplayFull(app, ctx, rt, 0);
    QueryPerformanceCounter(&tb); note(0, ms(ta, tb));
    ReleaseSRWLockExclusive(&g_capLock);
    {
        const double all = ms(t0, tb), gap = lastEnd.QuadPart ? ms(lastEnd, t0) : 0;
        sumAll += all; if (all > maxAll) maxAll = all; sumGap += gap; if (gap > maxGap) maxGap = gap;
        lastEnd = tb;
        if (++nT == 600) {
            Logf("simul: 2 monitors timing (600 frames, draw thread) - match draws avg/max ms: 1 %.2f/%.1f, 2 %.2f/%.1f, 3 %.2f/%.1f | all %.2f/%.1f | between frames %.2f/%.1f",
                 sumM[0] / nT, maxM[0], sumM[1] / nT, maxM[1], sumM[2] / nT, maxM[2], sumAll / nT, maxAll, sumGap / nT, maxGap);
            nT = 0; sumAll = maxAll = sumGap = maxGap = 0;
            for (int k = 0; k < kMaxMatches; k++) sumM[k] = maxM[k] = 0;
        }
    }
    g_perMon = false;
    monitors::EndSplitFrame(g_count);
}
void HookDrawJackInner(uintptr_t app, uintptr_t ctx, uintptr_t rt) {
    if (g_trace > 0) { g_trace--; Logf("trace drawJack ctx %p rt %p (%u frames left)", (void*)ctx, (void*)rt, g_trace); }
    if (g_drawFilter && !(g_on && g_view == View::Split)) g_drawFilter();
    if (!g_on || g_view != View::Split || !g_renderOk || (g_staleFn && g_staleFn())) { DrawCmds(app, ctx, rt, kMaxMatches); return; }
    if (!g_drawThread) { g_drawThread = GetCurrentThreadId(); Logf("simul: draw thread %lu", g_drawThread); }
    uint32_t dim = *reinterpret_cast<uint32_t*>(rt + 0x30);
    int rw = dim & 0xFFFF, rh = (dim >> 16) & 0x3FFF;
    int gw = *reinterpret_cast<int*>(app + 0x98), gh = *reinterpret_cast<int*>(app + 0x9C);
    g_full[0] = (rw - gw) / 2; g_full[1] = (rh - gh) / 2; g_full[2] = g_full[0] + gw; g_full[3] = g_full[1] + gh;
    g_rtRect[0] = 0; g_rtRect[1] = 0; g_rtRect[2] = rw; g_rtRect[3] = rh;
    static bool logged = false;
    if (!logged) { logged = true; Logf("simul: render target %dx%d, game rect %d,%d %dx%d", rw, rh, g_full[0], g_full[1], gw, gh); g_logRects = 8; }
    if (monitors::SplitOn()) { monitors::NoteTargetObject(rt, rw, rh); DrawPerMonitor(app, ctx, rt); return; }

    int liveCell = g_drawCell;   // the match the real render recorded (stepped last); -1 = none (all cards)
    if (liveCell < 0 || !SlotRect(liveCell, g_cell)) {
        liveCell = -1;
        g_cell[0] = g_full[0]; g_cell[1] = g_full[1]; g_cell[2] = g_full[0] + 1; g_cell[3] = g_full[1] + 1;
    }
    g_mapCtx = ctx; g_mapThread = GetCurrentThreadId();
    g_mapOn = true;
    DrawCmds(app, ctx, rt, kMaxMatches);   // the live match (its snapshot = the game's own render)

    AcquireSRWLockExclusive(&g_capLock);
    uintptr_t ga = App();   // the command buffer lives in the global app object, not in `app` (the jack)
    for (int i = 0; i < g_count && ga && g_dbg != 2; i++) {
        if (i == liveCell || i == g_drawCell) continue;   // (the live match is never replayed)
        Captured& c = g_cap[i];
        if (!c.valid || c.count <= 0) continue;
        int cellRect[4];
        if (!SlotRect(i, cellRect)) continue;
        auto& start = *reinterpret_cast<uint8_t**>(ga + kCmdStart);
        auto& wr = *reinterpret_cast<uint8_t**>(ga + kCmdWrite);
        auto& bytes = *reinterpret_cast<int*>(ga + kCmdBytes);
        auto& count = *reinterpret_cast<int*>(ga + kCmdCount);
        auto& parity = *reinterpret_cast<int*>(ga + kPalParity);
        auto* table = reinterpret_cast<void**>(ga + kPalTable);
        uint8_t* s0 = start; uint8_t* w0 = wr; int b0 = bytes, c0 = count, p0 = parity;
        void* savedTab[0x40];
        bool ownSet = c.ownSet;
        start = c.bytes.data(); wr = start + c.bytes.size();
        bytes = static_cast<int>(c.bytes.size()); count = c.count;
        if (ownSet) {   // match 3: its own palette textures in set 0 while it draws
            parity = 0;
            memcpy(savedTab, table, sizeof(savedTab));
            memcpy(table, g_palTex, sizeof(savedTab));
        } else {
            parity = c.parity;
        }
        // Its own texture objects (sprite tiles, HUD, select art) while its commands are replayed.
        auto* texTab = reinterpret_cast<void**>(ga + kTexTableOff);
        bool ownTex = g_m[i].tex.size() == kTexIds && g_live != i;
        if (ownTex) {
            memcpy(g_liveTex.data(), texTab, kTexIds * sizeof(void*));
            memcpy(texTab, g_m[i].tex.data(), kTexIds * sizeof(void*));
        }
        memcpy(g_cell, cellRect, sizeof(g_cell));
        g_second = true;
        DrawCmds(app, ctx, rt, i);   // (rewrite hook: match i's own fighter snapshot from its capture)
        g_second = false;
        if (ownTex) memcpy(texTab, g_liveTex.data(), kTexIds * sizeof(void*));
        if (ownSet) memcpy(table, savedTab, sizeof(savedTab));
        start = s0; wr = w0; bytes = b0; count = c0; parity = p0;
    }
    ReleaseSRWLockExclusive(&g_capLock);
    g_mapOn = false;
    // Put back the viewport the game last asked for, so the passes after this (filters, composite) see it.
    if (g_haveReq && g_dbg != 3) g_vpOrig(ctx, g_lastReq);
    g_haveReq = false;
}

using CreateFn = void* (*)(uint32_t id, uint32_t w, uint32_t h, uint64_t p4, uint32_t fmt, const void* src);

bool RangeFree(uint32_t lo, uint32_t hi) {
    for (uint32_t id = lo; id < hi; id++) if (gfx::EngineTexture(id)) return false;
    return true;
}

// Gives match m private copies of every texture MvC2 manages: for each id whose MvC2 record (gfx +
// 0x1E00A0 + id*0x18: u16 used, u16 game format, .., u16 w @+6, u16 h @+8, object @+0x10) is in use and
// owns the app table's object, a new texture of the same size / format is created (FUN_140048460 into the
// temporarily emptied id slot), the contents are copied on the GPU, and only match m's table / record
// copies point at it. Its uploads (sprite tiles every frame, HUD and select art when it loads) then can't
// touch the other matches' textures.
int CloneTextures(Match& mm, int m) {
    uintptr_t app = App();
    auto* table = reinterpret_cast<void**>(app + kTexTableOff);
    uint8_t* recs = GfxRecs();
    int made = 0, failed = 0;
    for (size_t id = 0; id < kTexIds; id++) {
        uint8_t* r = recs + id * kGfxRecSize;
        void* orig = table[id];
        if (!orig || *reinterpret_cast<uint16_t*>(r) != 1 || *reinterpret_cast<void**>(r + 0x10) != orig) continue;
        uint32_t fmt = *reinterpret_cast<uint16_t*>(r + 2), w = *reinterpret_cast<uint16_t*>(r + 6), h = *reinterpret_cast<uint16_t*>(r + 8);
        void* obj = nullptr;
        table[id] = nullptr;
        __try {
            obj = reinterpret_cast<CreateFn>(0x140048460)(static_cast<uint32_t>(id), w, h, 0, fmt, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            obj = nullptr;
        }
        if (!obj) obj = table[id];
        table[id] = orig;
        if (!obj || obj == orig) { failed++; continue; }
        gfx::CopyContents(obj, orig);
        mm.tex[id] = obj;
        *reinterpret_cast<void**>(mm.recs.data() + id * kGfxRecSize + 0x10) = obj;
        made++;
    }
    if (failed) Logf("simul: match %d: %d textures could not be cloned", m + 1, failed);
    return made;
}

// ---- Releasing a split's textures ----------------------------------------------------------------------
// Hidden matches (and the select copy) own texture objects nobody else has: the clones, and whatever the
// game created while that match was swapped in. When the split ends they're released with the engine's
// own FUN_140048890(id) (vtable +0x28 release, slot cleared), a few steps later so no draw still uses
// them. Objects in the live table or shared since the fork are never touched; nor the mod's own ids
// (0xF00+: palette set, select overlays, which the select modules keep pointers to).
std::vector<void*> g_forkTex;                               // live table at the fork (shared objects)
std::vector<void*> g_baseClones;                            // objects cloned for the select copy
std::vector<std::pair<uint32_t, void*>> g_release;          // (id, object) waiting to be released
int g_releaseIn = -1;                                       // steps left before releasing
// allParked: every match's table is parked in g_m (the live table is something else, e.g. the select copy).
void CollectTextures(bool allParked) {
    if (g_forkTex.size() != kTexIds) return;
    auto* live = reinterpret_cast<void**>(App() + kTexTableOff);
    std::unordered_set<void*> keep(live, live + kTexIds);
    keep.insert(g_forkTex.begin(), g_forkTex.end());
    std::unordered_set<void*> seen;
    auto consider = [&](const std::vector<void*>& t) {
        if (t.size() != kTexIds) return;
        for (uint32_t id = 0; id < 0xF00; id++) {
            void* o = t[id];
            if (o && !keep.count(o) && seen.insert(o).second) g_release.emplace_back(id, o);
        }
    };
    for (int k = 0; k < kMaxMatches; k++) {
        if (k < g_count && (allParked || k != g_live)) consider(g_m[k].tex);
        g_m[k].tex.clear();
        g_m[k].recs.clear();
    }
    // The select copy (unused): only its own clones (its other entries may be objects match 1 freed since).
    if (g_base.tex.size() == kTexIds)
        for (uint32_t id = 0; id < 0xF00; id++) {
            void* o = g_base.tex[id];
            if (o && !keep.count(o) && seen.count(o) == 0 &&
                std::find(g_baseClones.begin(), g_baseClones.end(), o) != g_baseClones.end()) {
                seen.insert(o);
                g_release.emplace_back(id, o);
            }
        }
    g_base = Match{};
    g_baseClones.clear();
    g_forkTex.clear();
    g_releaseIn = 5;
    Logf("simul: %zu textures of the split to release", g_release.size());
}
bool ReleaseSlot(uint32_t id) {
    __try {
        reinterpret_cast<void (*)(uint32_t)>(0x140048890)(id);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void PumpRelease() {
    if (g_releaseIn < 0 || --g_releaseIn > 0) return;
    if (g_drawing) { g_releaseIn = 1; return; }
    uintptr_t app = App();
    auto* live = reinterpret_cast<void**>(app + kTexTableOff);
    auto& special = *reinterpret_cast<uint32_t*>(app + 0xDBD04);   // FUN_140048890 resets it if it's the id
    uint32_t keptSpecial = special;
    int done = 0;
    for (size_t k = 0; k < g_release.size(); k++) {
        uint32_t id = g_release[k].first;
        void* saved = live[id];
        live[id] = g_release[k].second;
        if (ReleaseSlot(id)) done++;
        live[id] = saved;
    }
    special = keptSpecial;
    Logf("simul: released %d of %zu split textures", done, g_release.size());
    g_release.clear();
    g_releaseIn = -1;
}

// At a fork (live = match 0): every match starts with the live texture table / records, hidden matches
// get their own clones.
void SetupTextures() {
    auto* texTab = reinterpret_cast<void**>(App() + kTexTableOff);
    uint8_t* recs = GfxRecs();
    g_forkTex.assign(texTab, texTab + kTexIds);
    for (auto& m : g_m) {
        m.tex.assign(texTab, texTab + kTexIds);
        m.recs.assign(recs, recs + kTexIds * kGfxRecSize);
    }
    DWORD t0 = GetTickCount();
    int made = 0;
    for (int i = 1; i < g_count; i++) made += CloneTextures(g_m[i], i);
    // Select split: the mod's own select textures (rings, tag pairs, previews, arrows: ids 0xF80+) are
    // created per match by its own selui instance, so hidden matches start without them.
    if (g_selSplit)
        for (int i = 1; i < g_count; i++)
            for (size_t id = 0xF80; id < kTexIds; id++) g_m[i].tex[id] = nullptr;
    Logf("simul: textures cloned for %d hidden matches: %d objects, %lu ms", g_count - 1, made, GetTickCount() - t0);
}

// Match 3's palette textures: 0x40 textures like the game's palette set (256x1 RGBA), at free texture ids.
bool PreparePalettes() {
    bool ok = true;
    for (void* t : g_palTex) if (!t) ok = false;
    if (ok) return true;
    uintptr_t app = App();
    void* orig = *reinterpret_cast<void**>(app + kPalTable);
    for (uint32_t base : {0xF00u, 0xF40u}) {   // free ids below the mod's own 0xF80+ (see PrepareTiles)
        if (!RangeFree(base, base + 0x40)) continue;
        for (int i = 0; i < 0x40; i++) g_palTex[i] = gfx::CreateTexture(base + i, 256, 1);
        for (void* t : g_palTex) if (!t) { Logf("simul: palette textures for match 3 failed"); return false; }
        memset(g_palSnap, 0, sizeof(g_palSnap));   // differs from any real colours -> first capture uploads all
        uint32_t od = orig ? *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(orig) + 0x30) : 0;
        uint32_t nd = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(g_palTex[0]) + 0x30);
        Logf("simul: match 3 palette textures at ids 0x%X.. (game's: %ux%u fmt %u, ours: %ux%u fmt %u)", base,
             od & 0xFFFF, (od >> 16) & 0x3FFF, orig ? *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(orig) + 0x40) : 0,
             nd & 0xFFFF, (nd >> 16) & 0x3FFF, *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(g_palTex[0]) + 0x40));
        return true;
    }
    Logf("simul: no free texture ids for match 3's palettes");
    return false;
}

// ---- Match labels -------------------------------------------------------------------------------------
// Each match shows who plays it: a corner bracket in the player's colour at each top corner with an "nP"
// tag box in it. Drawn into the match's own commands (after its render), so they land in its cell.
bool g_labels = true;

// Re-emit the frame's final values of state commands 1, 2, 8, 9 (blend, shading, blend state, list
// type) before the flat quads, as selui does: the HUD's own end state draws untextured quads correctly.
void RestoreFrameState() {
    uintptr_t app = App();
    uint8_t* p = *reinterpret_cast<uint8_t**>(app + kCmdStart);
    int n = *reinterpret_cast<int*>(app + kCmdCount);
    int st[10]; for (int& v : st) v = -1;
    __try {
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            if (h[0] < 10 && h[1] == 4) st[h[0]] = *reinterpret_cast<int*>(p + 0x18);
            p += h[1] + 0x18;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    // Remember them: a results card is drawn into an empty buffer and reuses the last ones seen.
    static int known[10] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    for (int k : {1, 2, 8, 9}) {
        if (st[k] >= 0) known[k] = st[k]; else st[k] = known[k];
        if (st[k] >= 0) overlay::RawState(k, &st[k], 4);
    }
}

void DrawLabels(int m) {
    if (!g_labels || m < 0 || m >= kMaxMatches) return;
    RestoreFrameState();
    overlay::SetZ(0.0f);
    for (int side = 0; side < 2; side++) {
        int pl = g_labelPlayers[m][side];
        if (pl < 0) continue;
        // In the select split the input remap is on (the pair are virtual players 1 / 2), and
        // ColorArgb maps through it: ask for the virtual player then.
        uint32_t col = cursor::ColorArgb(g_selSplit ? side : pl);
        // Top corner of the player's side: a corner bracket (along the top edge and down the side) in
        // the player's colour, with the "nP" tag box in the corner.
        const uint32_t c = (col & 0x00FFFFFF) | 0xE0000000;
        const float tx = 6.f / 772.f, ty = 6.f / 540.f;   // bracket thickness (frame pixels -> NDC)
        const float armX = 0.30f, armY = 0.40f;           // bracket arm lengths
        float ox = side == 0 ? -1.f : 1.f - armX;          // horizontal arm's left edge
        overlay::Quad(ox, 1.f, ox + armX, 1.f - ty, c);
        float vx = side == 0 ? -1.f : 1.f - tx;
        overlay::Quad(vx, 1.f, vx + tx, 1.f - armY, c);
        const float px = 7.f;                              // font pixel in 1920x1080 frame pixels
        float bw = (2 * 6 * px + 2 * px) / 772.f;          // two characters + padding, in NDC
        float bh = (7 * px + 2 * px) / 540.f;
        float bx0 = side == 0 ? -1.f + tx : 1.f - tx - bw;
        float by0 = 1.f - ty;
        overlay::Quad(bx0, by0, bx0 + bw, by0 - bh, c);
        char tag[4] = {char('1' + pl), 'P', 0, 0};
        selui::Text(bx0 + px / 772.f, by0 - px / 540.f, tag, px, 0xFF101010);
    }
}

// Diagnostic: log texture-queue uploads that aren't sprite tiles (once per match + id + size).
void LogQueueNonTile(int m) {
    static std::vector<uint64_t> seen;
    __try {
        uint8_t* mach = Mach();
        auto* e = *reinterpret_cast<uint32_t**>(mach + 0x208);
        int n = *reinterpret_cast<int*>(mach + 0x210);
        for (int i = 0; e && i < n; i++) {
            bool tile = e[0] == 0 && e[1] >= kTileLo && e[1] < kTileHi;
            if (!tile) {
                uint64_t key = (uint64_t(m) << 48) | (uint64_t(e[0]) << 40) | (uint64_t(e[1]) << 24) | (e[2] << 12) | e[3];
                bool dup = false;
                for (uint64_t k : seen) dup |= k == key;
                if (!dup && seen.size() < 400) {
                    seen.push_back(key);
                    Logf("simul: queue upload match %d type %u id 0x%X %ux%u fmt 0x%X size 0x%X", m + 1, e[0], e[1], e[2], e[3], e[4], e[5]);
                }
            }
            e = reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(e + 6) + e[5]);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// After hidden match m's step: record its commands with the raw render callback and keep a copy.
void Capture(int m, bool ownSet) {
    if (!g_rawRender) return;
    uintptr_t app = App();
    // The match's own texture table is live (SwapIn), so its uploads land in its own texture objects.
    if (g_drawing) {
        g_overlaps++;
        if ((g_overlaps & (g_overlaps - 1)) == 0) Logf("simul: capture while the draw thread is drawing (%d times)", g_overlaps);
    }
    // The render's palette upload (FUN_140048970) flips the parity and uploads changed colours into that
    // parity's set. Match 3 must not touch the game's two sets: give that call its own textures + snapshot,
    // then put the table, snapshot and parity back.
    auto& parity = *reinterpret_cast<int*>(app + kPalParity);
    int p0 = parity, pn = p0 == 0 ? 1 : 0;
    auto* table = reinterpret_cast<void**>(app + kPalTable) + pn * 0x40;
    uint8_t* snap = reinterpret_cast<uint8_t*>(app + kPalSnapshot + pn * 0x1000);
    void* savedTab[0x40];
    static uint8_t savedSnap[0x1000];
    if (ownSet) {
        memcpy(savedTab, table, sizeof(savedTab));
        memcpy(table, g_palTex, sizeof(savedTab));
        memcpy(savedSnap, snap, sizeof(savedSnap));
        memcpy(snap, g_palSnap, sizeof(g_palSnap));
    }
    if (g_selSplit && g_ctx) g_ctx(m);
    g_rawRender();   // starts the buffer over (FUN_140048810 zeroes size + count) and records the hidden match
    if (g_selSplit && g_extras) g_extras(m);   // its select overlays / skins, like OnRender does for the live one
    DrawLabels(m);   // recording is still on (machine+0x774) until the next frame
    if (ownSet) {
        memcpy(g_palSnap, snap, sizeof(g_palSnap));
        memcpy(snap, savedSnap, sizeof(savedSnap));
        memcpy(table, savedTab, sizeof(savedTab));
        parity = p0;
    }
    uint8_t* start = *reinterpret_cast<uint8_t**>(app + kCmdStart);
    int bytes = *reinterpret_cast<int*>(app + kCmdBytes);
    int count = *reinterpret_cast<int*>(app + kCmdCount);
    AcquireSRWLockExclusive(&g_capLock);
    Captured& c = g_cap[m];
    c.bytes.assign(start, start + bytes);
    c.count = count;
    c.parity = parity;
    c.ownSet = ownSet;
    c.valid = true;
    ReleaseSRWLockExclusive(&g_capLock);
    if (g_snapFn) g_snapFn(m, true);   // this match's fighters (its state is live now), for the rewrite hook
    // The real render (after the shown match's step) starts a new buffer; undo our count.
    *reinterpret_cast<uint8_t**>(app + kCmdWrite) = start;
    *reinterpret_cast<int*>(app + kCmdBytes) = 0;
    *reinterpret_cast<int*>(app + kCmdCount) = 0;
}

bool InstallRender() {
    static bool tried = false, ok = false;
    if (tried) return ok;
    tried = true;
    g_drawOrig = reinterpret_cast<DrawJackFn>(Detour(kDrawJack, kDrawPro, sizeof(kDrawPro), reinterpret_cast<void*>(&HookDrawJack)));
    g_vpOrig = reinterpret_cast<SetViewportFn>(Detour(kSetViewport, kVpPro, sizeof(kVpPro), reinterpret_cast<void*>(&HookSetViewport)));
    g_clearOrig = reinterpret_cast<ClearFn>(Detour(kClear, kClearPro, sizeof(kClearPro), reinterpret_cast<void*>(&HookClear)));
    ok = g_drawOrig && g_vpOrig && g_clearOrig;
    g_renderOk = ok;
    Logf("simul: render hooks %s (draw %p, viewport %p, clear %p)", ok ? "installed" : "NOT installed",
         (void*)g_drawOrig, (void*)g_vpOrig, (void*)g_clearOrig);
    return ok;
}

// Follow-up: the game's state becomes the select screen saved at the split (block, palettes, textures,
// fighter data, function tables). The mod's own select textures (0xF80+) stay those of match 1's table,
// which belong to the select modules' instance 0 (the one used without a cell context).
uint64_t g_baseGlobals[(kGlobalsHi - kGlobalsLo) / 8];
// The copy is taken from match 1 once its select is set up (team table created, held for a second, no
// pick entered yet): a copy of the select's first frames, before the game's own select setup has run,
// went straight on to VERSUS with the last fight's teams when restored.
int g_baseWait = -1;   // -1 = no copy wanted; else frames match 1 has had its team table
void ResetBase(bool wanted) {
    g_base = Match{};
    g_baseWait = wanted ? 0 : -1;
}
// Live state = match 1, right after its step.
void MaybeSaveBase() {
    if (g_baseWait < 0) return;
    uint8_t* st = Block();
    bool noPicks = st[game::kPickCount] == 0 && st[game::kPickCount + game::kSideBlockStride] == 0;
    if (!noPicks) { g_baseWait = -1; Logf("simul: select copy not taken (picks entered first)"); return; }
    if (*reinterpret_cast<uint64_t*>(game::kTeamTablePtr) == 0) { g_baseWait = 0; return; }
    if (++g_baseWait < 20) return;
    g_baseWait = -1;
    size_t n = BlockSize();
    g_base.block.assign(st, st + n);
    const uint8_t* pal = reinterpret_cast<uint8_t*>(*reinterpret_cast<uintptr_t*>(game::kAppPtr) + kAppPalettes);
    g_base.pal.assign(pal, pal + kAppPalettesSize);
    g_base.fdata.assign(FighterData(), FighterData() + kFighterDataSize);
    auto* ft = reinterpret_cast<const uint8_t*>(kFnTables);
    g_base.fntab.assign(ft, ft + kFnTablesSize);
    if (const uint8_t* sa = StagingArea()) g_base.staging.assign(sa, sa + kStagingSize);
    memcpy(g_baseGlobals, reinterpret_cast<void*>(kGlobalsLo), sizeof(g_baseGlobals));
    auto* texTab = reinterpret_cast<void**>(App() + kTexTableOff);
    uint8_t* recs = GfxRecs();
    g_base.tex.assign(texTab, texTab + kTexIds);
    g_base.recs.assign(recs, recs + kTexIds * kGfxRecSize);
    int made = CloneTextures(g_base, 3);
    g_baseClones.clear();
    for (size_t id = 0; id < kTexIds; id++) if (g_base.tex[id] != texTab[id]) g_baseClones.push_back(g_base.tex[id]);
    Logf("simul: select copy saved for a final match (%d textures cloned)", made);
}

void FdReset();
bool RestoreBase() {
    if (g_base.block.size() != BlockSize() || g_base.tex.size() != kTexIds || g_base.fdata.size() != kFighterDataSize ||
        g_base.fntab.size() != kFnTablesSize || g_base.pal.size() != kAppPalettesSize)
        return false;
    auto* texTab = reinterpret_cast<void**>(App() + kTexTableOff);
    void* const* m0 = g_live == 0 ? texTab : g_m[0].tex.data();
    for (size_t id = 0xF80; id < kTexIds; id++) g_base.tex[id] = m0[id];
    // Park the live match's table first (its own textures are released with the other cells').
    if (g_m[g_live].tex.size() == kTexIds) memcpy(g_m[g_live].tex.data(), texTab, kTexIds * sizeof(void*));
    memcpy(Block(), g_base.block.data(), BlockSize());
    memcpy(reinterpret_cast<uint8_t*>(*reinterpret_cast<uintptr_t*>(game::kAppPtr) + kAppPalettes), g_base.pal.data(), kAppPalettesSize);
    memcpy(texTab, g_base.tex.data(), kTexIds * sizeof(void*));
    memcpy(GfxRecs(), g_base.recs.data(), kTexIds * kGfxRecSize);
    memcpy(FighterData(), g_base.fdata.data(), kFighterDataSize);
    FdReset();
    memcpy(reinterpret_cast<uint8_t*>(kFnTables), g_base.fntab.data(), kFnTablesSize);
    if (uint8_t* sa = StagingArea()) if (g_base.staging.size() == kStagingSize) memcpy(sa, g_base.staging.data(), kStagingSize);
    Cur()[0] = Cur()[1] = Prev()[0] = Prev()[1] = 0;
    // The MvC2 globals page around the state pointer back to its values at the split (pointers set at the
    // fight load, the team table...; they point into the arena, whose allocation state is in the block).
    auto* gl = reinterpret_cast<uint64_t*>(kGlobalsLo);
    int changed = 0;
    for (size_t k = 0; k < sizeof(g_baseGlobals) / 8; k++)
        if (gl[k] != g_baseGlobals[k] && changed++ < 40)
            Logf("simul: select copy: global %llX was %llX, at the split %llX", (unsigned long long)(kGlobalsLo + k * 8),
                 (unsigned long long)gl[k], (unsigned long long)g_baseGlobals[k]);
    memcpy(gl, g_baseGlobals, sizeof(g_baseGlobals));
    Logf("simul: select copy: %d globals restored", changed);
    g_live = 0;
    g_base = Match{};
    return true;
}

// timing (frame-rate work, 2026-12-16): ms per frame in swaps / steps / captures, and how many 4 KB pages of each
// swapped area changed while a match was live (sampled), logged every 600 frames by Frame.
double g_tSwap = 0, g_tStep = 0, g_tCap = 0;
double QpcMs(const LARGE_INTEGER& a, const LARGE_INTEGER& b) {
    static LARGE_INTEGER f{}; if (!f.QuadPart) QueryPerformanceFrequency(&f);
    return double(b.QuadPart - a.QuadPart) * 1000.0 / double(f.QuadPart);
}

// Fighter data fast swap (frame-rate work, 2026-12-16: the 2 x 8 MB copy per swap was 6.5 of the 8 ms the three
// matches took a frame; measured: 0 pages change while a match is live in its fight, two matches differ in ~480 of
// 2016 pages). While both matches have been fighting for kFdSettle frames and the live area is known to equal the
// live match's parked copy, the copy-out is skipped (one 1/32 slice is compared each swap, as a check: a difference
// falls back to full copies) and the copy-in writes only the pages where the two parked copies differ (cached per
// pair, rebuilt when either copy changes). Select, loading, win screens: full copies as before.
constexpr int kFdSettle = 600, kFdSlices = 32;   // (180 was too early: each match's data changed once ~3 s into the fight)
bool g_fdVerified[kMaxMatches] = {};   // whole area compared once since the match's fight settled
int g_fdOwner = -1;                    // match whose parked fighter data equals the live area exactly (-1 unknown)
extern uint8_t g_fdSame[kMaxMatches][kMaxMatches][kFighterDataSize / 4096];
uint32_t g_fdVer[kMaxMatches] = {};    // bumped when a match's parked copy is rewritten
int g_fdFight[kMaxMatches] = {};       // consecutive frames each match has been in its fight
uint32_t g_fdCheck = 0;
struct FdDiff { int a = -1, b = -1; uint32_t va = 0, vb = 0; std::vector<uint32_t> pages; };
FdDiff g_fdDiff[kMaxMatches * kMaxMatches];
long g_fdFast = 0, g_fdFull = 0, g_fdMiss = 0;   // swaps per kind (logged with the timing)
void FdReset() {
    g_fdOwner = -1;
    memset(g_fdSame, 0, sizeof(g_fdSame));
    for (uint32_t& v : g_fdVer) v++;   // (the parked copies were made again)
    for (int& f : g_fdFight) f = 0;
    for (bool& v : g_fdVerified) v = false;
    for (auto& d : g_fdDiff) d = FdDiff{};
}
void FdNoteFight(int i, bool fighting) {
    if (i < 0 || i >= kMaxMatches) return;
    g_fdFight[i] = fighting ? g_fdFight[i] + 1 : 0;
    if (g_fdFight[i] < kFdSettle) g_fdVerified[i] = false;
}
const std::vector<uint32_t>& FdPages(int a, int b) {
    FdDiff& d = g_fdDiff[a * kMaxMatches + b];
    if (d.a != a || d.b != b || d.va != g_fdVer[a] || d.vb != g_fdVer[b]) {
        d.a = a; d.b = b; d.va = g_fdVer[a]; d.vb = g_fdVer[b]; d.pages.clear();
        const uint8_t* x = g_m[a].fdata.data(); const uint8_t* y = g_m[b].fdata.data();
        for (uint32_t o = 0; o < kFighterDataSize; o += 4096) if (memcmp(x + o, y + o, 4096)) d.pages.push_back(o);
    }
    return d.pages;
}
// The full swap in 8 parts over up to 4 threads, page by page (2026-12-24: the plain copies cost 5-10 ms a frame for three
// matches until their fights settle): a page of the live area is copied out only where it differs from L's parked copy, and
// i's page is copied in only where the two parked copies differ (g_fdSame, forgotten when either page changes). The result is
// the same bytes as copying everything. The caller works too and returns when every part is done.
constexpr LONG kFdParts = 8;
constexpr size_t kFdPages = kFighterDataSize / 4096;
static_assert(kFighterDataSize % (size_t(kFdParts) * 4096) == 0, "fighter data parts");
uint8_t g_fdSame[kMaxMatches][kMaxMatches][kFdPages] = {};   // parked copies a (< b) and b: 0 not known, 1 the same, 2 differ
struct FdJob { int L = 0, i = 0; uint8_t* live = nullptr; uint8_t* out = nullptr; const uint8_t* in = nullptr; volatile LONG next = 0, changed = 0; } g_fdJob;
bool PageSame(const uint8_t* a, const uint8_t* b) {
    for (size_t o = 0; o < 4096; o += 64) {
        __m128i d = _mm_setzero_si128();
        for (size_t k = 0; k < 64; k += 16)
            d = _mm_or_si128(d, _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + o + k)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + o + k))));
        if (_mm_movemask_epi8(_mm_cmpeq_epi8(d, _mm_setzero_si128())) != 0xFFFF) return false;
    }
    return true;
}
void FdParts() {
    FdJob& J = g_fdJob;
    constexpr size_t n = kFdPages / size_t(kFdParts);
    for (LONG k; (k = InterlockedIncrement(&J.next) - 1) < kFdParts;) {
        LONG changed = 0;
        for (size_t p = size_t(k) * n; p < size_t(k + 1) * n; p++) {
            const size_t o = p * 4096;
            if (!PageSame(J.live + o, J.out + o)) {
                memcpy(J.out + o, J.live + o, 4096);
                changed++;
                for (int m = 0; m < kMaxMatches; m++) if (m != J.L) g_fdSame[(std::min)(m, J.L)][(std::max)(m, J.L)][p] = 0;
            }
            uint8_t& same = g_fdSame[(std::min)(J.L, J.i)][(std::max)(J.L, J.i)][p];
            if (!same) same = PageSame(J.out + o, J.in + o) ? 1 : 2;
            if (same == 2) memcpy(J.live + o, J.in + o, 4096);
        }
        if (changed) InterlockedExchangeAdd(&J.changed, changed);
    }
}
void CALLBACK FdWork(PTP_CALLBACK_INSTANCE, PVOID, PTP_WORK) { FdParts(); }
bool FdFullSwap(uint8_t* live, int L, int i) {   // true = L's parked copy changed
    static PTP_WORK work = CreateThreadpoolWork(FdWork, nullptr, nullptr);
    g_fdJob.L = L; g_fdJob.i = i; g_fdJob.live = live; g_fdJob.out = g_m[L].fdata.data(); g_fdJob.in = g_m[i].fdata.data();
    g_fdJob.changed = 0;
    InterlockedExchange(&g_fdJob.next, 0);
    if (work) for (int k = 0; k < 3; k++) SubmitThreadpoolWork(work);
    FdParts();
    if (work) WaitForThreadpoolWorkCallbacks(work, FALSE);   // (all three back: none can still see this job at the next swap)
    return g_fdJob.changed != 0;
}
void SwapFighterData(int L, int i) {
    uint8_t* fd = FighterData();
    bool fast = g_fdOwner == L && g_fdFight[L] >= kFdSettle && g_fdFight[i] >= kFdSettle;
    if (fast && !g_fdVerified[L]) {   // the first fast swap of a fight: the whole area must match L's parked copy
        if (memcmp(fd, g_m[L].fdata.data(), kFighterDataSize)) {
            fast = false; g_fdMiss++; g_fdFight[L] = 0;
            if (g_fdMiss < 8) Logf("simul: fighter data of match %d still changing in its fight: full copies, settling again", L + 1);
        } else g_fdVerified[L] = true;
    } else if (fast) {   // then one slice per swap, as a check
        constexpr size_t slice = kFighterDataSize / kFdSlices;
        const size_t off = size_t(g_fdCheck++ % kFdSlices) * slice;
        if (memcmp(fd + off, g_m[L].fdata.data() + off, slice)) {
            fast = false; g_fdMiss++; g_fdFight[L] = 0;
            if (g_fdMiss < 8) Logf("simul: fighter data changed while match %d was live (slice %zu): full copies, settling again", L + 1, off / slice);
        }
    }
    if (fast) {
        for (uint32_t o : FdPages(L, i)) memcpy(fd + o, g_m[i].fdata.data() + o, 4096);
        g_fdFast++;
    } else {
        if (FdFullSwap(fd, L, i)) g_fdVer[L]++;
        g_fdFull++;
    }
    g_fdOwner = i;
}
void SwapIn(int i) {
    if (g_live == i) return;
    LARGE_INTEGER sw0, sw1; QueryPerformanceCounter(&sw0);
    struct T { LARGE_INTEGER& a; LARGE_INTEGER& b; ~T() { QueryPerformanceCounter(&b); g_tSwap += QpcMs(a, b); } } tm{sw0, sw1};
    size_t n = BlockSize();
    memcpy(g_m[g_live].block.data(), Block(), n);
    memcpy(Block(), g_m[i].block.data(), n);
    uint8_t* pal = reinterpret_cast<uint8_t*>(*reinterpret_cast<uintptr_t*>(game::kAppPtr) + kAppPalettes);
    memcpy(g_m[g_live].pal.data(), pal, kAppPalettesSize);
    memcpy(pal, g_m[i].pal.data(), kAppPalettesSize);
    if (g_m[i].tex.size() == kTexIds && g_m[g_live].tex.size() == kTexIds) {
        auto* texTab = reinterpret_cast<void**>(App() + kTexTableOff);
        memcpy(g_m[g_live].tex.data(), texTab, kTexIds * sizeof(void*));
        memcpy(texTab, g_m[i].tex.data(), kTexIds * sizeof(void*));
        uint8_t* recs = GfxRecs();
        memcpy(g_m[g_live].recs.data(), recs, kTexIds * kGfxRecSize);
        memcpy(recs, g_m[i].recs.data(), kTexIds * kGfxRecSize);
    }
    if (g_ownData) {
        SwapFighterData(g_live, i);
        auto* ft = reinterpret_cast<uint8_t*>(kFnTables);
        memcpy(g_m[g_live].fntab.data(), ft, kFnTablesSize);
        memcpy(ft, g_m[i].fntab.data(), kFnTablesSize);
        auto* gl = reinterpret_cast<uint8_t*>(kGlobalsLo);
        memcpy(g_m[g_live].globals.data(), gl, kGlobalsSize);
        memcpy(gl, g_m[i].globals.data(), kGlobalsSize);
        if (uint8_t* sa = StagingArea()) {
            memcpy(g_m[g_live].staging.data(), sa, kStagingSize);
            memcpy(sa, g_m[i].staging.data(), kStagingSize);
        }
    }
    g_live = i;
}

bool g_pairs = false;   // Ctrl+F4 fork: match i keeps only pick slot i alive on both sides
int  g_request = 0;     // RequestPairs(): fork this many pair matches as soon as a fight is running

// ---- Pair matches that start with their own pick slot on point ----------------------------------------
// The team table (state+0x32500 + side*0x18 + order*8 -> record) and each record's team order +0x569 are
// built once when character select starts (FUN_140628020: order = pick slot +0x6D3); the fight start then
// spawns whoever is first in the table. While armed, the block is snapshotted before every step; on the
// step where MvC2's mode byte 0 turns 2 (match), that frame is run again from the snapshot once per extra
// pair with table + order swapped beforehand (pick slot k first), and each result becomes pair k's match.
// The frame is deterministic, so every match starts as if its pair had been picked first.
bool PrepareSplit();         // below
int  g_armed = 0;            // pair matches to create at the next match start (0 = off)
std::vector<uint8_t> g_preBlock, g_prePal;
uint8_t g_preMode = 0xFF;

uint8_t ModeByte0() {
    __try {
        return **reinterpret_cast<uint8_t**>(game::kModePtr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0xFF;
    }
}

// A few hundred frames after the split (once the characters are loaded, each into its own fighter slot's
// memory) FUN_1406274F0 builds the fight's team: order +0x569 = pick slot +0x6D3, table[side][order] =
// record, and the order-0 record spawns on point. (Exchanging the character choice +0x6C0 instead made
// the matches load different characters into the same slot memory -> crash; the table / order are
// rebuilt, so reordering them at the split doesn't stick either.) So match k exchanges the pick slot field
// of pick slots 0 and k: same loads in every match, but slot k comes out first.
constexpr size_t kRecPickSlot = 0x6D3;
void SwapChoice(int k) {
    if (k <= 0 || k > 2) return;
    uint8_t* st = Block();
    for (int side = 0; side < 2; side++) {
        uint8_t* r0 = st + game::kCharRecBase + (side + 0 * 2) * game::kSideBlockStride;
        uint8_t* rk = st + game::kCharRecBase + (side + k * 2) * game::kSideBlockStride;
        std::swap(r0[kRecPickSlot], rk[kRecPickSlot]);
    }
}

// Log helper: on-screen flag (+0x000) and order (+0x569) of the six records.
void LogRecords(const char* what) {
    uint8_t* st = Block();
    char b[160]; int w = 0;
    for (int i = 0; i < 6; i++) {
        uint8_t* r = st + game::kCharRecBase + i * game::kSideBlockStride;
        w += _snprintf_s(b + w, sizeof(b) - w, _TRUNCATE, " [%d] id %02X on %d ord %d", i, r[1], r[0], r[game::kCharOrder]);
    }
    Logf("simul: %s:%s", what, b);
}

// Pair mode: in match i every fighter whose pick slot != i is held at 0 health (like the Versus fillers),
// so the game brings pick slot i in and that pair fights alone.
bool g_tagIn = true;   // false when the split was made at the fight start (each pair's choice in pick slot 0)
void HoldPair(int i) {
    uint8_t* st = Block();
    for (int side = 0; side < 2; side++)
        for (int slot = 0; slot < 3; slot++) {
            if (slot == i) continue;
            uint8_t* rec = st + game::kCharRecBase + (side + slot * 2) * game::kSideBlockStride;
            *reinterpret_cast<uint16_t*>(rec + game::kCharHealth) = 0;
            *reinterpret_cast<uint16_t*>(rec + game::kCharRedHealth) = 0;
        }
}

// Pick slot of side's current point character in the live block (-1 if unknown).
int PointSlot(int side) {
    __try {
        uintptr_t tbl = *reinterpret_cast<uintptr_t*>(game::kTeamTablePtr);
        uintptr_t rec = *reinterpret_cast<uintptr_t*>(tbl + game::kTeamFirst + side * game::kSideStride);
        uintptr_t base = reinterpret_cast<uintptr_t>(Block()) + game::kCharRecBase;
        if (rec < base) return -1;
        size_t idx = (rec - base) / game::kSideBlockStride;
        return idx < 6 && idx % 2 == size_t(side) ? int(idx / 2) : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// Pair mode: until pick slot i is on point on a side, that side's input is replaced by the tag combo for
// team order i (LP+LK = partner 1, HP+HK = partner 2), pressed 4 frames out of every 16 (the game only
// accepts the tag in neutral, after "FIGHT").
uint32_t TagIn(int i, int side, uint32_t w, uint64_t frame) {
    if (!g_tagIn || i <= 0 || PointSlot(side) == i) return w;
    uint32_t combo = i == 1 ? (game::kLP | game::kLK) : (game::kHP | game::kHK);
    return (frame % 16) < 4 ? combo : 0;
}

// ---- One music track ---------------------------------------------------------------------------------
// MvC2 queues its sound commands with FUN_14006B5D0(op, a, b, c) (16-byte entries at mgr +0x346AC, count
// +0x34AAC, max 64; mgr = [0x142EBC010]); op 1 / 2 = BGM, op 8 = play SE. Replaced by an identical
// function that drops BGM commands while a non-primary match is being stepped (TheSplitScreenGuy: one music track,
// every other sound mixed from all matches).
constexpr uintptr_t kSndQueue = 0x14006B5D0;
bool g_hiddenStep = false;
int  g_bgmDropped = 0;
bool (*g_bgmFilter)(uint32_t op, uint32_t& a, uint32_t& b, uint32_t& c) = nullptr;   // music.cpp (stage music)
void (*g_bgmHidden)(uint32_t a, uint32_t b, uint32_t c) = nullptr;   // music.cpp: a hidden match's play
void HookSndQueue(uint32_t op, uint32_t a, uint32_t b, uint32_t c) {
    if (g_hiddenStep && op != 8) {
        static uint32_t seenOps = 0;
        // op 0 = stop BGM, 1 = play BGM, 2 = BGM volume (dispatcher FUN_14006B6E0); 5 = stop SE (kept).
        bool bgm = op <= 2;
        if (op < 32 && !(seenOps & (1u << op))) { seenOps |= 1u << op; Logf("simul: sound op %u from a hidden match (%s)", op, bgm ? "dropped" : "kept"); }
        if (bgm) { g_bgmDropped++; if (op == 1 && g_bgmHidden) g_bgmHidden(a, b, c); return; }
    }
    if (op <= 2 && g_bgmFilter && !g_bgmFilter(op, a, b, c)) return;   // false = dropped (custom track plays)
    uintptr_t mgr = *reinterpret_cast<uintptr_t*>(0x142EBC010);
    if (!mgr) return;
    int& n = *reinterpret_cast<int*>(mgr + 0x34AAC);
    if (n >= 0x40) return;
    auto* e = reinterpret_cast<uint32_t*>(mgr + 0x346AC + size_t(n) * 0x10);
    e[0] = op; e[1] = a; e[2] = b; e[3] = c;
    n++;
}
void InstallSndQueueHook() {
    static bool done = false;
    if (done) return;
    done = true;
    auto* fn = reinterpret_cast<uint8_t*>(kSndQueue);
    const uint8_t expect[7] = {0x4C, 0x8B, 0x15, 0x39, 0x0A, 0xE5, 0x02};   // mov r10, [0x142EBC010]
    if (memcmp(fn, expect, sizeof(expect)) != 0) { Logf("simul: sound queue not hooked (unexpected bytes)"); return; }
    uint8_t patch[14] = {0xFF, 0x25, 0, 0, 0, 0};
    uintptr_t to = reinterpret_cast<uintptr_t>(&HookSndQueue);
    memcpy(patch + 6, &to, 8);
    DWORD old;
    if (!VirtualProtect(fn, sizeof(patch), PAGE_EXECUTE_READWRITE, &old)) return;
    memcpy(fn, patch, sizeof(patch));
    VirtualProtect(fn, sizeof(patch), old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, sizeof(patch));
    Logf("simul: sound queue hooked (one music track)");
}

// ---- Results per cell (select split) -----------------------------------------------------------------
// A cell is finished at its KO: both sides had health during the fight, then one side's fighters are all
// at 0 (fillers always are). The KO slow-motion / "K.O." text plays for kKoFrames, then the cell is no
// longer stepped, so the game never reaches its win poses / VERSUS result screen; a results card replaces
// it. A fight that leaves the match without a KO (time over) is finished when InMatch drops (fallback).
constexpr int kKoFrames = 120, kGameOverFrames = 300;
constexpr int kKoFramesTourney = 270;   // a tournament: time for the winner's pose before the card (TheSplitScreenGuy 2026-12-29: 2 s was too fast)
struct CellResult {
    bool live = false;     // both sides had health in this fight
    bool done = false;
    int koAt = -1;         // g_frames when the KO was seen
    int winner = -1;       // side 0 / 1, -1 = draw
    uint16_t hp[6] = {};   // fighter health (record order) at the KO / last fight frame
    int doneAt = -1;       // g_frames when it finished (collapse countdown)
    int steps = 0;         // how long the fight ran
    CellHero heroes[6] = {};   // the same moment as hp, with red health / team order / assist type (deciding round)
};
CellResult g_res[kMaxMatches];
// Winner portraits of every cell's fighters, taken when the cell finishes (its state is the live one then):
// [cell][side][pick], 256x256 RGBA rows bottom-up (artrep::WinnerRgba); empty = none.
std::vector<uint32_t> g_art[kMaxMatches][2][3];
int g_cellTeam = 1;        // fighters per side in a cell (Heroes per Player)
bool g_cardDirty[kMaxMatches + 1] = {true, true, true, true};   // [kMaxMatches] = the team result card
int g_gameOverAt = -1;     // g_frames when every cell was done
int g_teamWinner = -2;     // after the game: 0 / 1 / -1 draw
bool g_final = false;      // both teams have survivors and a follow-up match was accepted
bool g_endedByGameOver = false;   // the split ended through a cell (game over, no final match)
bool (*g_winScreenFn)(int) = nullptr;   // party: cell k shows its winner screen

void ReadHealth(uint16_t* hp, int* sum0, int* sum1) {
    uint8_t* st = Block();
    *sum0 = *sum1 = 0;
    for (int r = 0; r < 6; r++) {
        hp[r] = *reinterpret_cast<uint16_t*>(st + game::kCharRecBase + r * game::kSideBlockStride + game::kCharHealth);
        (r % 2 ? *sum1 : *sum0) += hp[r];
    }
}

// The portraits of cell i's fighters (its state must be the live one).
void TakeArt(int i) {
    for (int side = 0; side < 2; side++)
        for (int pick = 0; pick < 3; pick++) {
            std::vector<uint32_t>& img = g_art[i][side][pick];
            img.clear();
            if (pick < g_cellTeam && !artrep::WinnerRgba(side + 2 * pick, &img)) img.clear();
        }
}

// After match i's step: update its result.
void TrackResult(int i, bool inMatch, bool winScreen) {
    CellResult& r = g_res[i];
    if (r.done) return;
    uint16_t hp[6]; int s0, s1;
    ReadHealth(hp, &s0, &s1);
    if (inMatch && s0 > 0 && s1 > 0 && !r.live) {
        r.live = true;
        if (g_roundOver && tourney::OneAtATime()) TakeArt(i);   // the first card already shows everybody
    }
    if (!r.live) return;
    if (inMatch && r.koAt < 0) {
        r.steps++;
        memcpy(r.hp, hp, sizeof(hp));
        for (int k = 0; k < 6; k++) {
            const uint8_t* rec = Block() + game::kCharRecBase + k * game::kSideBlockStride;
            r.heroes[k] = CellHero{hp[k], *reinterpret_cast<const uint16_t*>(rec + game::kCharRedHealth),
                                   rec[game::kCharOrder], rec[game::kRecAssistType]};
        }
        if (s0 == 0 || s1 == 0) { r.koAt = int(g_frames); Logf("simul: match %d K.O. (%s down)", i + 1, s0 == 0 ? (s1 == 0 ? "both sides" : "left side") : "right side"); }
    }
    bool koDone = r.koAt >= 0 && int(g_frames) - r.koAt >= (g_roundOver ? kKoFramesTourney : kKoFrames);
    // No K.O. but the fight is over (time over): the game is on its winner screen. InMatch stays true
    // there, so that's the signal; the winner is the side with more health left (as the game decides).
    if (koDone || !inMatch || winScreen) {
        int a = 0, b = 0;
        for (int k = 0; k < 6; k++) (k % 2 ? b : a) += r.hp[k];
        r.winner = a > b ? 0 : b > a ? 1 : -1;
        r.done = true;
        r.doneAt = int(g_frames);
        TakeArt(i);
        {   // the characters that really fought (a test compares them with the select's picks)
        int id[6];
        for (int r = 0; r < 6; r++) id[r] = *(Block() + game::kCharRecBase + r * game::kSideBlockStride + 0x6C0);
        Logf("simul: match %d fought with %02X %02X %02X vs %02X %02X %02X", g_live + 1, id[0], id[2], id[4], id[1], id[3], id[5]);
    }
    Logf("simul: match %d card art: team size %d, left %d/%d/%d, right %d/%d/%d", i + 1, g_cellTeam,
             !g_art[i][0][0].empty(), !g_art[i][0][1].empty(), !g_art[i][0][2].empty(),
             !g_art[i][1][0].empty(), !g_art[i][1][1].empty(), !g_art[i][1][2].empty());
        g_cardDirty[i] = g_cardDirty[kMaxMatches] = true;
        Logf("simul: match %d finished (%s): %s", i + 1, koDone ? "K.O." : winScreen ? "winner screen, no K.O. seen" : "left the fight",
             r.winner < 0 ? "draw" : r.winner == 0 ? "left side wins" : "right side wins");
    }
}

// ---- Results cards: MvC2-style backdrop (the winner's colour, diagonal light streaks) with the winners'
// portraits, composed on the CPU into one texture per card (the overlay's textured quads ignore texture
// alpha, so the portraits are blended here), text on top. Card textures: ids 0xFD8 + cell, 0xFDB = team.
constexpr int kCardW = 512, kCardH = 384;   // the 4:3 game frame
constexpr uint32_t kCardTex = 0xFD8;

uint32_t Mul(uint32_t argb, float k) {
    auto ch = [&](int sh) { float v = float((argb >> sh) & 0xFF) * k; return uint32_t(v > 255.f ? 255.f : v < 0 ? 0 : v); };
    return 0xFF000000u | ch(16) << 16 | ch(8) << 8 | ch(0);
}

// rgb (0..255 floats) of an ARGB colour.
void Rgb(uint32_t argb, float* c) { c[0] = float((argb >> 16) & 0xFF); c[1] = float((argb >> 8) & 0xFF); c[2] = float(argb & 0xFF); }

// Builds the card image (rows bottom-up, RGBA bytes): backdrop in `color`, portraits right-aligned, the
// first one in front (as the game's winner screen).
void BuildCard(uint32_t color, const std::vector<const std::vector<uint32_t>*>& art, gfx::Image* img) {
    // (2026-12-29: the picture is drawn in cardart.h, the look of the tournament's graphics - rays, dots, a hard shadow under
    // the portraits; a match's own card has a dark strip along the bottom for its status line, the team result has none.)
    img->width = kCardW; img->height = kCardH;
    cardart::Build(color, art, kCardW, kCardH, &img->px, g_gameOverAt < 0);
}
// Makes texture `id` show the card (created once, refilled when its content changed) and puts it in every
// match's texture table (cards are replayed with their match's table).
void UploadCard(uint32_t id, const gfx::Image& img) {
    void* obj = gfx::EngineTexture(id);
    if (!obj) obj = gfx::CreateTexture(id, kCardW, kCardH);
    if (!obj) return;
    gfx::Write(obj, img);
}
void ShareCardTex(uint32_t id) {
    void* obj = gfx::EngineTexture(id);
    if (!obj) return;
    for (auto& m : g_m) if (m.tex.size() == kTexIds) m.tex[id] = obj;
}

// The card of cell m (or the team result once every cell is done): texture + text.
void CaptureCard(int m) {
    uintptr_t app = App();
    if (g_ctx) g_ctx(-1);   // real player numbers / colours
    const CellResult& r = g_res[m];
    bool team = g_gameOverAt >= 0;
    int key = team ? kMaxMatches : m;
    uint32_t tex = kCardTex + uint32_t(key);
    uint32_t color;
    if (team && g_roundOver) color = tourney::CardColor();
    else if (team) color = g_final ? 0xFFC9952F : g_teamWinner < 0 ? 0xFF6A7088 : g_teamWinner == 0 ? 0xFFE3141F : 0xFF1A56C4;
    else color = r.winner >= 0 ? cursor::ColorArgb(g_labelPlayers[m][r.winner]) : 0xFF6A7088;
    if (g_cardDirty[key]) {
        g_cardDirty[key] = false;
        std::vector<const std::vector<uint32_t>*> art;
        if (team && g_roundOver) {   // tournament: one match = the winner's whole team, else every winner's first hero
            for (int k = 0; k < g_count; k++)
                for (int p = 0; p < (g_count == 1 ? 3 : 1) && g_res[k].winner >= 0; p++)
                    if (!g_art[k][g_res[k].winner][p].empty()) art.push_back(&g_art[k][g_res[k].winner][p]);
        } else if (team) {   // the winning team's players: each one's first hero
            int side = g_teamWinner >= 0 ? g_teamWinner : 0;
            if (!g_final && g_teamWinner >= 0)
                for (int k = 0; k < g_count; k++) if (!g_art[k][side][0].empty()) art.push_back(&g_art[k][side][0]);
        } else if (r.winner >= 0) {   // the winner's whole team
            for (int p = 0; p < 3; p++) if (!g_art[m][r.winner][p].empty()) art.push_back(&g_art[m][r.winner][p]);
        }
        gfx::Image img;
        BuildCard(color, art, &img);
        UploadCard(tex, img);
    }
    ShareCardTex(tex);

    reinterpret_cast<void (*)(int)>(0x140048810)(1);   // new command buffer, recording on
    RestoreFrameState();
    overlay::SetZ(0.0f);
    overlay::SetBlendFunc(1, 0);
    if (gfx::EngineTexture(tex)) overlay::TexQuad(-1.f, 1.f, 1.f, -1.f, tex, 0xFFFFFFFF);
    else overlay::Quad(-1.f, 1.f, 1.f, -1.f, Mul(color, 0.4f));
    // The lettering (cardart.h, 2026-12-29): recorded every frame, so the waiting dots and the countdown move.
    const float L = -0.9f;
    if (team && g_roundOver) {
        cardart::Styled(L, 0.78f, tourney::CardTitle(), 13.f, 0xFFFFFFFF, cardart::kGold, 0xFF000000, 0xFF6A3C00);
        uint32_t c = 0;
        for (int i = 0; const char* s = tourney::CardLine(i, &c); i++) cardart::Plain(L, 0.2f - 0.2f * i, s, 6.5f, c | 0xFF000000);
    } else if (team) {
        int w0 = 0, w1 = 0, won[kMaxMatches];
        uint32_t wonCol[kMaxMatches];
        for (int k = 0; k < g_count; k++) {
            if (g_res[k].winner == 0) w0++;
            if (g_res[k].winner == 1) w1++;
            won[k] = g_res[k].winner >= 0 ? g_labelPlayers[k][g_res[k].winner] : -1;
            wonCol[k] = won[k] >= 0 ? cursor::ColorArgb(won[k]) | 0xFF000000 : 0xFFD0D0D0;
        }
        cardart::Team(g_final ? 2 : g_teamWinner < 0 ? 1 : 0, g_teamWinner, w0, w1, g_count, won, wonCol);
    } else {
        int active = 0;
        for (int k = 0; k < g_count; k++) if (!g_res[k].done) active++;
        int left = g_collapseDelay * 60 - (int(g_frames) - r.doneAt);
        const bool closing = g_collapse && !g_roundOver && active > 0 && left > 0;
        cardart::Cell(m, r.winner >= 0 ? g_labelPlayers[m][r.winner] : -1, color | 0xFF000000, closing ? (left + 59) / 60 : 0, active > 0, unsigned(g_frames));
    }
    uint8_t* start = *reinterpret_cast<uint8_t**>(app + kCmdStart);
    int bytes = *reinterpret_cast<int*>(app + kCmdBytes);
    int count = *reinterpret_cast<int*>(app + kCmdCount);
    AcquireSRWLockExclusive(&g_capLock);
    Captured& c = g_cap[m];
    c.bytes.assign(start, start + bytes);
    c.count = count; c.parity = *reinterpret_cast<int*>(app + kPalParity); c.ownSet = false; c.valid = true;
    ReleaseSRWLockExclusive(&g_capLock);
    if (g_snapFn) g_snapFn(m, false);   // a results card: no fighters
    *reinterpret_cast<uint8_t**>(app + kCmdWrite) = start;
    *reinterpret_cast<int*>(app + kCmdBytes) = 0;
    *reinterpret_cast<int*>(app + kCmdCount) = 0;
}

uint32_t (*g_wordFilter)(int player, int side, uint32_t w) = nullptr;
void StepMatch(int i, uint32_t p1, uint32_t p2, StepWith step) {
    SwapIn(i);
    g_hiddenStep = (i != g_shown);
    struct Clear { ~Clear() { g_hiddenStep = false; } } clear;
    if (g_selSplit && g_splitStep) {
        Match& m = g_m[i];
        Prev()[0] = m.cur[0]; Prev()[1] = m.cur[1];
        m.prev[0] = m.cur[0]; m.prev[1] = m.cur[1];
        g_splitStep(i);   // writes this match's cur words and runs the step
        m.cur[0] = Cur()[0]; m.cur[1] = Cur()[1];
        return;
    }
    if (g_wordFilter) { p1 = g_wordFilter(2 * i, 0, p1); p2 = g_wordFilter(2 * i + 1, 1, p2); }
    if (g_pairs) { p1 = TagIn(i, 0, p1, g_frames); p2 = TagIn(i, 1, p2, g_frames); }
    Match& m = g_m[i];
    m.prev[0] = m.cur[0]; m.prev[1] = m.cur[1];
    m.cur[0] = p1 & 0xFFFFFF; m.cur[1] = p2 & 0xFFFFFF;
    Prev()[0] = m.prev[0]; Prev()[1] = m.prev[1];
    Cur()[0] = m.cur[0];   Cur()[1] = m.cur[1];
    if (g_pairs) HoldPair(i);
    step();
    if (g_pairs) HoldPair(i);
}

// Deterministic test inputs (no real controllers involved).
uint32_t TestWord(int side, int i, int variant) {
    using namespace game;
    if (variant) return (i % 20 < 10 ? kDown : 0) | (i % 9 == 0 ? kHP : 0);
    if (side == 0) return (i % 40 < 20 ? kRight : kLeft) | (i % 12 == 0 ? kLP : 0) | (i % 23 == 0 ? kHK : 0);
    return (i % 30 < 15 ? kLeft : 0) | (i % 17 == 0 ? kHK : 0) | (i % 29 == 0 ? (kUp | kRight) : 0);
}

int Diff(const uint8_t* a, const uint8_t* b, size_t n, char* where, size_t wn) {
    int d = 0; size_t w = 0; where[0] = 0;
    for (size_t k = 0; k < n; k++) {
        if (a[k] == b[k]) continue;
        if (d < 12 && w + 24 < wn) w += _snprintf_s(where + w, wn - w, _TRUNCATE, " +%zX(%02X/%02X)", k, a[k], b[k]);
        d++;
    }
    return d;
}

// Shift+F4: (1) run 90 frames from snapshot S twice -> must be identical (pure function of the block);
// (2) run them again while a second match B is stepped between every frame -> A must still be identical
// (no state leaks between matches through anything outside the block). Then S is restored.
void SelfTest(StepWith step) {
    const int N = 90;
    size_t n = BlockSize();
    std::vector<uint8_t> S(Block(), Block() + n), R1, R2, R3, B;
    uint32_t c0[2] = {Cur()[0], Cur()[1]}, p0[2] = {Prev()[0], Prev()[1]};
    auto run = [&](bool interleave) {
        memcpy(Block(), S.data(), n);
        uint32_t pc[2] = {0, 0}, bc[2] = {0, 0};
        for (int i = 0; i < N; i++) {
            if (interleave) {
                std::vector<uint8_t> A(Block(), Block() + n);
                memcpy(Block(), B.data(), n);
                Prev()[0] = bc[0]; Prev()[1] = bc[1];
                bc[0] = TestWord(0, i, 1); bc[1] = TestWord(1, i, 1);
                Cur()[0] = bc[0]; Cur()[1] = bc[1];
                step();
                memcpy(B.data(), Block(), n);
                memcpy(Block(), A.data(), n);
            }
            Prev()[0] = pc[0]; Prev()[1] = pc[1];
            pc[0] = TestWord(0, i, 0); pc[1] = TestWord(1, i, 0);
            Cur()[0] = pc[0]; Cur()[1] = pc[1];
            step();
        }
        return std::vector<uint8_t>(Block(), Block() + n);
    };
    DWORD t0 = GetTickCount();
    R1 = run(false);
    R2 = run(false);
    // Match B = S advanced 30 frames with other inputs.
    memcpy(Block(), S.data(), n);
    for (int i = 0; i < 30; i++) { Cur()[0] = TestWord(0, i, 1); Cur()[1] = TestWord(1, i, 1); step(); }
    B.assign(Block(), Block() + n);
    R3 = run(true);
    memcpy(Block(), S.data(), n);
    Cur()[0] = c0[0]; Cur()[1] = c0[1]; Prev()[0] = p0[0]; Prev()[1] = p0[1];
    char w1[400], w2[400], w3[400];
    int d12 = Diff(R1.data(), R2.data(), n, w1, sizeof(w1));
    int d13 = Diff(R1.data(), R3.data(), n, w2, sizeof(w2));
    int dS = Diff(S.data(), R1.data(), n, w3, sizeof(w3));
    Logf("simul self-test (%zu-byte block, %d frames, %lu ms): S->R1 changed %d bytes; replay diff %d%s; "
         "interleaved diff %d%s", n, N, GetTickCount() - t0, dS, d12, w1, d13, w2);
}

}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }
void SetRender(void (*raw)()) { g_rawRender = raw; }
void SetHiddenBgm(void (*fn)(uint32_t a, uint32_t b, uint32_t c)) { g_bgmHidden = fn; }
void SetBgmFilter(bool (*fn)(uint32_t op, uint32_t& a, uint32_t& b, uint32_t& c)) { g_bgmFilter = fn; InstallSndQueueHook(); }
void SetLayout(int layout, bool letterbox) { g_layout = layout < 0 || layout > 2 ? 0 : layout; g_letterbox = letterbox; }
bool Active() { return g_on; }
void RestoreOverlayState() { RestoreFrameState(); }
bool Drawing() { return g_drawing != 0; }
long long FrameBudget() {
    // 1450 KB of command data per 1920 KB of usable arena (2026-12-07/08 Rimeforge: 1.45 MB of frame data filled
    // 1792 KB of vertices). Usable = the arena size now (the game's 2 MB until GrowArena raised it) - 0x20000 "Common".
    uint32_t size = kArenaGameSize;
    __try {
        const uintptr_t r = *reinterpret_cast<uintptr_t*>(0x142EBD8F0);
        if (r) size = *reinterpret_cast<uint32_t*>(r + 0x867950);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    if (size < kArenaGameSize - 0x20000) size = kArenaGameSize;   // (read inside the render thread's -0x20000 window)
    if (size > 64u << 20) size = kArenaGameSize;
    const long long usable = (long long)size - 0x20000;
    return usable * 1450 / 1920;
}
void GrowArena() {
    if (g_on && g_arenaDone && !g_arenaFailLogged && !g_arenaIni && !g_arenaSimul) {
        g_arenaSimul = true; g_arenaRest = uint32_t(g_arenaWant); g_arenaWant = 8 << 20; g_arenaMade = 0; g_arenaDone = false;
    }
    if (g_arenaDone) return;
    if (g_arenaWant < 0) {
        int mb = input::IniPath().empty() ? -1 : int(GetPrivateProfileIntW(L"gfx", L"vertexArenaMB", -1, input::IniPath().c_str()));
        if (mb < 0) mb = 6; else g_arenaIni = true;
        g_arenaWant = mb <= 2 ? 0 : (mb > 32 ? 32 : mb) << 20;
        if (!g_arenaWant) { g_arenaDone = true; Logf("vertex arena: the game's own 2 MB (vertexArenaMB %d)", mb); return; }
    }
    const int r = GrowArenaStep(uint32_t(g_arenaWant));
    if (r == 1) g_arenaMade++;
    if (r == 2) {
        g_arenaDone = true;
        Logf("vertex arena: %d MB (%d vertex buffers remade at run time)", g_arenaWant >> 20, g_arenaMade);
    }
    if (r == -1 && !g_arenaFailLogged) {
        g_arenaFailLogged = true;
        g_arenaDone = true;
        Logf("vertex arena: can't grow it (unexpected buffer state), staying at %u MB", g_arenaRest >> 20);
    }
}
bool SetDrawFilter(void (*fn)()) {
    if (!InstallRender()) return false;
    g_drawFilter = fn;
    return true;
}
bool SetCmdRewrite(CmdRewrite fn, void (*snapshot)(int, bool)) {
    if (!InstallRender()) return false;
    g_snapFn = snapshot;
    g_rewrite = fn;
    return true;
}
int  Shown() { return g_shown; }
void ArmPairs(int matches) {
    int n = matches < 2 ? 0 : matches > kMaxMatches ? kMaxMatches : matches;
    if (n != g_armed) Logf(n ? "simul: armed for %d pair matches at the next match start" : "simul: disarmed", n);
    g_armed = n;
}

// ---- Diagnostic: which MvC2 memory does a match load write? (party.ini [simul] arenadiff=1) -----------
// At a normal fight start every 4 KB page of the 512 MB arena ([machine+0]) is hashed; 450 frames later
// (characters + stage loaded) again, and the changed pages are logged as ranges.
bool g_arenaDiff = false;
std::vector<uint64_t> g_pageHash;
int g_diffCountdown = -1;
constexpr size_t kArenaSize = 0x20000000 - 0x1000;   // allocation 0x20000000 from arena - 0x1000
void HashPages(std::vector<uint64_t>& out) {
    const uint64_t* a = *reinterpret_cast<const uint64_t**>(Mach());
    size_t pages = kArenaSize / 0x1000;
    out.resize(pages);
    for (size_t p = 0; p < pages; p++) {
        uint64_t h = 1469598103934665603ull;
        const uint64_t* q = a + p * 512;
        for (int i = 0; i < 512; i++) h = (h ^ q[i]) * 1099511628211ull;
        out[p] = h;
    }
}
// The exe's writable data (MvC2 globals live there too, e.g. per-slot character function tables).
constexpr uintptr_t kExeDataLo = 0x140A00000, kExeDataHi = 0x1440E8000;
std::vector<uint64_t> g_exeHash;
void HashExe(std::vector<uint64_t>& out) {
    size_t pages = (kExeDataHi - kExeDataLo) / 0x1000;
    out.assign(pages, 0);
    for (size_t p = 0; p < pages; p++) {
        uintptr_t a = kExeDataLo + p * 0x1000;
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(reinterpret_cast<void*>(a), &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
            !(mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY)) || (mbi.Protect & PAGE_GUARD)) continue;
        uint64_t h = 1469598103934665603ull;
        const uint64_t* q = reinterpret_cast<const uint64_t*>(a);
        for (int i = 0; i < 512; i++) h = (h ^ q[i]) * 1099511628211ull;
        out[p] = h;
    }
}
void DiffExe() {
    std::vector<uint64_t> now;
    HashExe(now);
    char b[400]; int w = 0, inLine = 0, ranges = 0;
    b[0] = 0;
    for (size_t p = 0; p < now.size(); p++) {
        if (now[p] == g_exeHash[p]) continue;
        ranges++;
        w += _snprintf_s(b + w, sizeof(b) - w, _TRUNCATE, " %llX", (unsigned long long)(kExeDataLo + p * 0x1000));
        if (++inLine == 12) { Logf("simul: exe diff pages:%s", b); w = 0; inLine = 0; b[0] = 0; }
    }
    if (inLine) Logf("simul: exe diff pages:%s", b);
    Logf("simul: exe diff over the load: %d pages changed", ranges);
}

// Byte-level: snapshots of the exe data pages at fight start (A), after the load (B) and 60 frames later
// (C). Bytes with A != B but B == C changed because of the load (not every frame): logged as ranges.
std::vector<uint8_t> g_exeA, g_exeB;
std::vector<size_t> g_exePages;   // page indexes that changed over the load
void CopyExePages(const std::vector<size_t>& pages, std::vector<uint8_t>& out) {
    out.resize(pages.size() * 0x1000);
    for (size_t i = 0; i < pages.size(); i++) memcpy(out.data() + i * 0x1000, reinterpret_cast<void*>(kExeDataLo + pages[i] * 0x1000), 0x1000);
}
void ExeLoadOnly() {
    std::vector<uint8_t> c;
    CopyExePages(g_exePages, c);
    char b[400]; int w = 0, inLine = 0, ranges = 0;
    b[0] = 0;
    for (size_t i = 0; i < g_exePages.size(); i++)
        for (size_t o = 0; o < 0x1000; ) {
            size_t k = i * 0x1000 + o;
            bool load = g_exeA[k] != g_exeB[k] && g_exeB[k] == c[k];
            if (!load) { o++; continue; }
            size_t e = o;
            while (e < 0x1000 && g_exeA[i * 0x1000 + e] != g_exeB[i * 0x1000 + e] && g_exeB[i * 0x1000 + e] == c[i * 0x1000 + e]) e++;
            uintptr_t a = kExeDataLo + g_exePages[i] * 0x1000 + o;
            w += _snprintf_s(b + w, sizeof(b) - w, _TRUNCATE, " %llX+%zX", (unsigned long long)a, e - o);
            ranges++;
            if (++inLine == 10) { Logf("simul: exe load-only bytes:%s", b); w = 0; inLine = 0; b[0] = 0; }
            o = e;
        }
    if (inLine) Logf("simul: exe load-only bytes:%s", b);
    Logf("simul: exe load-only ranges: %d", ranges);
}

std::vector<size_t> g_exeReadable;
std::vector<uint8_t> g_exeFull;
void SnapExeA() {
    g_exeReadable.clear();
    for (size_t p = 0; p < g_exeHash.size(); p++) if (g_exeHash[p]) g_exeReadable.push_back(p);
    CopyExePages(g_exeReadable, g_exeFull);
}
void SnapExeB() {
    g_exePages.clear(); g_exeA.clear();
    for (size_t i = 0; i < g_exeReadable.size(); i++) {
        const uint8_t* now = reinterpret_cast<const uint8_t*>(kExeDataLo + g_exeReadable[i] * 0x1000);
        if (memcmp(now, g_exeFull.data() + i * 0x1000, 0x1000) == 0) continue;
        g_exePages.push_back(g_exeReadable[i]);
        g_exeA.insert(g_exeA.end(), g_exeFull.begin() + i * 0x1000, g_exeFull.begin() + (i + 1) * 0x1000);
    }
    CopyExePages(g_exePages, g_exeB);
    std::vector<uint8_t>().swap(g_exeFull);
}

void DiffPages() {
    DiffExe();
    std::vector<uint64_t> now;
    HashPages(now);
    char b[400]; int w = 0, ranges = 0, inLine = 0; size_t total = 0;
    b[0] = 0;
    for (size_t p = 0; p < now.size(); ) {
        if (now[p] == g_pageHash[p]) { p++; continue; }
        size_t q = p;
        while (q < now.size() && (now[q] != g_pageHash[q] || (q + 1 < now.size() && now[q + 1] != g_pageHash[q + 1]))) q++;
        total += q - p; ranges++;
        w += _snprintf_s(b + w, sizeof(b) - w, _TRUNCATE, " %zX-%zX", p * 0x1000, q * 0x1000);
        if (++inLine == 10) { Logf("simul: arena diff ranges:%s", b); w = 0; inLine = 0; b[0] = 0; }
        p = q;
    }
    if (inLine) Logf("simul: arena diff ranges:%s", b);
    Logf("simul: arena diff over the load: %d ranges, %zu pages (0x%zX bytes) changed", ranges, total, total * 0x1000);
}

bool g_preInMatch = false;
void BeforeStep(bool (*inMatch)()) {
    static uint32_t lastLogged = 0xFFFFFFFF;
    g_preMode = ModeByte0();
    g_preInMatch = inMatch();
    if (!g_armed || g_on) return;
    const uint8_t* mb = *reinterpret_cast<uint8_t**>(game::kModePtr);
    uint32_t w = mb[1] | (mb[2] << 8) | (mb[3] << 16) | (uint32_t(mb[4]) << 24);
    if (w != lastLogged) {
        lastLogged = w;
        Logf("simul: (armed) mode bytes %02X %02X %02X %02X %02X", mb[0], mb[1], mb[2], mb[3], mb[4]);
    }
    __try {
        size_t n = BlockSize();
        g_preBlock.assign(Block(), Block() + n);
        const uint8_t* pal = reinterpret_cast<uint8_t*>(App() + kAppPalettes);
        g_prePal.assign(pal, pal + kAppPalettesSize);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_preBlock.clear();
    }
}

void AfterStep(StepWith step, bool (*inMatch)()) {
    if (g_arenaDiff && !g_on) {
        bool now = inMatch();
        if (!g_preInMatch && now && g_diffCountdown < 0) {
            HashPages(g_pageHash);
            HashExe(g_exeHash);
            SnapExeA();
            g_diffCountdown = 510;
            Logf("simul: arena diff: fight start, %zu pages hashed", g_pageHash.size());
        } else if (g_diffCountdown > 0) {
            --g_diffCountdown;
            if (g_diffCountdown == 60) { DiffPages(); SnapExeB(); }
            if (g_diffCountdown == 0) ExeLoadOnly();
        }
    }
    if (!g_armed || g_on || g_preBlock.empty()) return;
    // Only the step that starts the fight: the pick slots (+0x56A) get filled then, which makes the
    // team tables "valid" (InMatch) for the first time.
    if (g_preInMatch || !inMatch()) return;
    // This step re-initialised the fighter records and the team order (+0x569 from the pick slot); the
    // characters themselves are loaded and spawned over the next frames from the team table. So each pair
    // match is a copy of this state with its pick slot put first.
    (void)step;
    LogRecords("fight start");
    int n = g_armed;
    g_armed = 0;
    size_t bs = BlockSize();
    uint8_t* pal = reinterpret_cast<uint8_t*>(App() + kAppPalettes);
    std::vector<uint8_t> base(Block(), Block() + bs);
    for (int k = n - 1; k >= 0; k--) {
        memcpy(Block(), base.data(), bs);
        SwapChoice(k);
        g_m[k].block.assign(Block(), Block() + bs);
        g_m[k].pal.assign(pal, pal + kAppPalettesSize);
    }
    // The live block is now match 1's (k = 0, unchanged).
    for (int i = 0; i < kMaxMatches; i++) {
        g_m[i].cur[0] = Cur()[0]; g_m[i].cur[1] = Cur()[1];
        g_m[i].prev[0] = Prev()[0]; g_m[i].prev[1] = Prev()[1];
    }
    g_count = n;
    SetupTextures();
    g_live = 0; g_shown = 0; g_on = true; g_frames = 0; g_pairs = true; g_request = 0; g_tagIn = false;
    g_ownData = false;
    g_view = PrepareSplit() ? View::Split : View::Only;
    Logf("simul: match setup split into %d pair matches (pick slot k on point in match k), view %s", n,
         g_view == View::Split ? "split" : "match 1");
}

void SetArenaDiff(bool on) { g_arenaDiff = on; }
void SetCollapse(bool on) { g_collapse = on; }
bool Collapse() { return g_collapse; }
void SetCollapseDelay(int seconds) { g_collapseDelay = seconds < 0 ? 0 : seconds > 10 ? 10 : seconds; }
int CollapseDelay() { return g_collapseDelay; }
void SetCollapseAnim(bool on) { g_collapseAnim = on; }
bool CollapseAnim() { return g_collapseAnim; }
void SetCellTeamSize(int n) { g_cellTeam = n < 1 ? 1 : n > 3 ? 3 : n; }
void SetSelectHooks(void (*splitStep)(int), void (*context)(int), void (*extras)(int)) {
    g_splitStep = splitStep; g_ctx = context; g_extras = extras;
}
void RequestSelectSplit(int matches) {
    g_selSplitReq = matches < 1 ? 0 : matches > kMaxMatches ? kMaxMatches : matches;
}
bool SelectSplit() { return g_on && g_selSplit; }
bool SelectCopyPending() { return g_on && g_selSplit && g_baseWait >= 0; }
void SetFollowUpHook(bool (*followUp)(const int*, const int*, int)) { g_followUpFn = followUp; }
bool CellHeroes(int cell, CellHero out[6]) {
    if (cell < 0 || cell >= g_count || cell >= kMaxMatches) return false;
    memcpy(out, g_res[cell].heroes, sizeof(g_res[cell].heroes));
    return true;
}
void SetCellPlayers(int k, int left, int right) { if (k >= 0 && k < kMaxMatches) { g_labelPlayers[k][0] = left; g_labelPlayers[k][1] = right; } }
int CellPlayer(int k, int side) { return k >= 0 && k < kMaxMatches ? g_labelPlayers[k][side & 1] : -1; }
void SetRoundHooks(bool (*over)(const int*, const int*, const int*, int), void (*go)(), void (*fight)(int, int, int, int)) {
    g_roundOver = go ? over : nullptr; g_roundGo = go; g_fightOver = fight;
}
void SetStaleHook(bool (*stale)()) { g_staleFn = stale; }
const uint32_t* CellArt(int k, int side, int hero) {
    if (k < 0 || k >= kMaxMatches || hero < 0 || hero > 2) return nullptr;
    const auto& a = g_art[k][side & 1][hero];
    return a.size() == 256 * 256 ? a.data() : nullptr;
}
bool CellDone(int k) { return g_on && k >= 0 && k < g_count && g_res[k].done; }
bool CellFighting(int k) { return g_on && k >= 0 && k < g_count && g_res[k].live && !g_res[k].done; }
bool CellState(int k, int hp[2], int* winner) {
    if (!g_on || !g_selSplit || k < 0 || k >= g_count) return false;
    const CellResult& r = g_res[k];
    hp[0] = r.hp[0] + r.hp[2] + r.hp[4]; hp[1] = r.hp[1] + r.hp[3] + r.hp[5];
    *winner = r.done ? r.winner : -1;
    return true;
}
bool EndedByGameOver() { return g_endedByGameOver; }
void SetWinScreenHook(bool (*winScreen)(int)) { g_winScreenFn = winScreen; }
int LiveMatch() { return g_live; }
int FirstRunningCell() {   // the first cell whose fight isn't finished (0 when none / no split)
    if (!g_on) return 0;
    if (g_seqAt >= 0) return g_seqAt;   // One at a Time: the one being fought
    for (int k = 0; k < g_count && k < kMaxMatches; k++) if (!g_res[k].done) return k;
    return 0;
}
void RequestPairs(int matches) { g_request = matches < 2 ? 0 : matches > kMaxMatches ? kMaxMatches : matches; }
void BeforeRender() {}
void AfterRender() { if (g_on && g_view == View::Split) DrawLabels(g_shown); }

namespace {
void InvalidateCaptures() {
    AcquireSRWLockExclusive(&g_capLock);
    for (auto& c : g_cap) c.valid = false;
    ReleaseSRWLockExclusive(&g_capLock);
    g_layoutReset = true;
}
// Split view needs the render hooks, a tile range per hidden match and (3 matches) match 3's palettes.
bool PrepareSplit() {
    if (!InstallRender()) return false;
    return g_count < 3 || PreparePalettes();
}
const char* LayoutName() { return g_layout == 2 ? "grid (2 + 1)" : g_layout == 1 ? "stacked" : "side by side"; }
}  // namespace

// Ends the split: the shown match's state becomes the game's (block, textures, fighter data, globals...),
// the others' textures are released a few steps later.
void StopSplit(const char* why, int which, bool swapShown = true) {
    if (swapShown) SwapIn(g_shown);
    g_on = false;
    g_ownData = false;
    if (g_selSplit && g_ctx) g_ctx(-1);
    g_selSplit = false;
    g_final = false;
    InvalidateCaptures();
    CollectTextures(false);
    Logf("simul: %s (match %d) after %llu frames; kept match %d", why, which + 1, (unsigned long long)g_frames, g_shown + 1);
}

// A new launch: the mod's step doesn't run in the collection's menus, so MvC2 has usually restarted by
// now and the live state is the new game's — keep whatever is live (no swap back to a match).
void Abort(const char* why) {
    if (!g_on) return;
    StopSplit(why, g_live, false);
}

void SetWordFilter(uint32_t (*fn)(int, int, uint32_t)) { g_wordFilter = fn; }
bool Frame(bool (*inMatchFn)(), StepWith step, PlayerWord word, bool (*connected)(int)) {
    bool inMatch = inMatchFn();
    auto keyDown = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0 || testkeys::Held(vk); };   // (or a test script's key)
    bool shift = keyDown(VK_SHIFT);
    bool ctrl = keyDown(VK_CONTROL);
    const bool dev = input::DevKeys();   // (testing keys: off for players)
    bool f4 = dev && keyDown(VK_F4);
    bool f3 = dev && keyDown(VK_F3);
    bool f4Edge = f4 && !g_f4, f3Edge = f3 && !g_f3;
    g_f4 = f4; g_f3 = f3;
    __try {
        if (!Mach() || !Block() || BlockSize() == 0 || BlockSize() > 0x100000) return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }

    // (not with Ctrl: Ctrl+Shift+F4 ends the final match, party.cpp; the self test in the same frame left the shown palettes stale)
    if (f4Edge && shift && !ctrl && inMatch && !g_on) { SelfTest(step); return true; }

    auto stop = [&](const char* why, int which) { StopSplit(why, which); };
    PumpRelease();
    if (f4Edge && ctrl && shift && g_on) {
        // Debug (results / final match test), one cell per press (1, 2, 3, 1...): cell k's losing side
        // (right in cells 1 / 3, left in cell 2) drops to 0 health, the winner keeps 40 / 90 / 140 at most. With 2-3
        // heroes each, the winner's 2nd hero keeps half of that (20 more red health) and one hero is K.O.'d: the 3rd
        // in cell 1, the 2nd in cell 2 (so the deciding round has something to leave out). Ctrl+Shift+Space+F4: the
        // left side wins every cell (a clear 2-0).
        static int next = 0;
        int k0 = g_seqAt >= 0 ? g_seqAt : next % g_count;   // (One at a Time: the one being fought)
        next++;
        for (int k = k0; k == k0; k++) {
            uint8_t* st = (k == g_live) ? Block() : g_m[k].block.data();
            int loser = (k % 2 == 0 || keyDown(VK_SPACE)) ? 1 : 0;
            for (int r = 0; r < 6; r++) {
                auto* hp = reinterpret_cast<uint16_t*>(st + game::kCharRecBase + r * game::kSideBlockStride + game::kCharHealth);
                uint16_t cap = (r % 2 == loser) ? 0 : static_cast<uint16_t>(40 + 50 * k);
                uint16_t redCap = cap;
                if (cap && g_cellTeam > 1 && r / 2 > 0) {
                    const bool down = r / 2 == (k % 2 == 0 ? 2 : 1);
                    cap = down ? 0 : static_cast<uint16_t>(cap / 2);
                    redCap = down ? 0 : static_cast<uint16_t>(cap + 20);
                }
                if (*hp > cap) *hp = cap;
                // Red (recoverable) health too, else a partner off screen regains health (Duo / Full Team).
                auto* red = reinterpret_cast<uint16_t*>(st + game::kCharRecBase + r * game::kSideBlockStride + game::kCharRedHealth);
                if (*red > redCap) *red = redCap;
            }
        }
        Logf("simul: debug: cell %d decided (%s side wins)", k0 + 1, k0 % 2 == 0 || keyDown(VK_SPACE) ? "left" : "right");
        f4Edge = false;
    }
    if (f4Edge && ctrl && g_on) { g_trace = 2; Logf("simul: tracing render calls"); f4Edge = false; }
    int forkCount = 0;
    bool forkPairs = false;
    if (g_request && inMatch && !g_on) { forkCount = g_request; forkPairs = true; g_request = 0; }
    bool ownData = false;
    if (g_selSplitReq && !g_on && !inMatch) {
        forkCount = g_selSplitReq; ownData = true; g_selSplitReq = 0;
        g_selSplit = g_splitStep && g_ctx;
    }
    if (f4Edge && !shift && !g_on) {
        // In a fight: fork the running match. Elsewhere (character select): split now, every match runs its
        // own select and later loads its own characters (own fighter data).
        forkCount = (connected(4) || connected(5)) ? 3 : 2;
        forkPairs = ctrl && inMatch;
        ownData = !inMatch;
    }
    if (f4Edge && !shift && g_on) stop("stopped by F4", g_shown);
    else if (forkCount) {
        {
            size_t n = BlockSize();
            const uint8_t* pal = reinterpret_cast<uint8_t*>(*reinterpret_cast<uintptr_t*>(game::kAppPtr) + kAppPalettes);
            g_ownData = ownData;
            for (auto& m : g_m) {
                m.block.assign(Block(), Block() + n);
                m.pal.assign(pal, pal + kAppPalettesSize);
                if (ownData) {
                    m.fdata.assign(FighterData(), FighterData() + kFighterDataSize);
                    auto* ft = reinterpret_cast<const uint8_t*>(kFnTables);
                    m.fntab.assign(ft, ft + kFnTablesSize);
                }
                if (ownData) {
                    auto* gl = reinterpret_cast<const uint8_t*>(kGlobalsLo);
                    m.globals.assign(gl, gl + kGlobalsSize);
                    const uint8_t* sa = StagingArea();
                    if (sa) m.staging.assign(sa, sa + kStagingSize);
                    else m.staging.assign(kStagingSize, 0);
                }
                m.cur[0] = m.cur[1] = m.prev[0] = m.prev[1] = 0;
            }
            FdReset();
            ResetBase(g_selSplit);   // the copy itself: MaybeSaveBase, after match 1's steps
            g_final = false;
            g_endedByGameOver = false;
            g_seqAt = -1; g_seqCard = false;
            artrep::SetWinnerArt(nullptr);
            g_count = forkCount;
            for (auto& r : g_res) r = CellResult{};
            for (auto& cell : g_art) for (auto& side : cell) for (auto& img : side) img.clear();
            for (bool& d : g_cardDirty) d = true;
            g_layoutReset = true;
            g_gameOverAt = -1; g_teamWinner = -2; g_drawCell = 0;
            InstallSndQueueHook();
            SetupTextures();
            g_live = 0; g_shown = 0; g_on = true; g_frames = 0; g_pairs = forkPairs; g_tagIn = true;
            g_view = PrepareSplit() ? View::Split : View::Only;
            Logf("simul: forked the match into %d matches%s (block %p, 0x%zX bytes), view %s, layout %s, step thread %lu. "
                 "F3 = split / single matches, Shift+F3 = layout", g_count, g_pairs ? " (pairs: match i = pick slot i only)" : "",
                 Block(), n, g_view == View::Split ? "split" : "match 1", LayoutName(), GetCurrentThreadId());
        }
    }
    if (!g_on) return false;
    if (!inMatch && !g_ownData) { stop("left the fight", g_live); return false; }
    if (f3Edge && ctrl) { g_dbg = (g_dbg + 1) % 4; Logf("simul: debug variant %d", g_dbg); f3Edge = false; }
    if (f3Edge && !shift) {
        // split -> match 1 -> match 2 (-> match 3) -> split
        if (g_view == View::Split) { g_view = View::Only; g_shown = 0; }
        else if (g_shown + 1 < g_count) g_shown++;
        else { g_view = View::Split; g_shown = 0; if (!PrepareSplit()) g_view = View::Only; }
        if (g_view == View::Split) Logf("simul: view split"); else Logf("simul: view match %d", g_shown + 1);
    }
    if (f3Edge && shift) {
        int nl = g_count >= 3 ? 3 : 2;   // grid only exists for 3 matches
        int k = (g_layout * 2 + (g_letterbox ? 0 : 1) + 1) % (nl * 2);
        g_layout = k / 2; g_letterbox = (k % 2) == 0;
        Logf("simul: layout %s, %s", LayoutName(), g_letterbox ? "letterbox" : "stretch");
    }

    // Hidden matches first, the shown one last (its draw lists are the ones the render callback uses).
    // In split view each hidden match's draw commands are captured right after its step.
    int ended = -1;
    LARGE_INTEGER t0, t1, fq;
    QueryPerformanceCounter(&t0);
    int hiddenCaptured = 0, active = 0;
    auto seqOver = [&]() {   // One at a Time: the fight being shown is over, its card goes up
        const CellResult& f = g_res[g_seqAt];
        int health = 0;
        for (int q = f.winner; q >= 0 && q < 6; q += 2) health += f.hp[q];
        g_fightOver(g_seqAt, f.winner, health, f.steps);
        g_seqCard = true;
    };
    if (g_selSplit) {
        // The live (real-render) match must be a running one: move off a finished cell.
        for (int k = 0; k < g_count; k++) if (!g_res[k].done) active++;
        if (active > 0 && g_roundOver && tourney::OneAtATime() && g_fightOver) {
            if (g_seqAt < 0 && g_frames > 30 && !vsel::AnyInSelect()) {
                g_seqAt = tourney::CurrentCell();
                if (g_seqAt < 0 || g_seqAt >= g_count) g_seqAt = 0;
                Logf("simul: one at a time: match %d of %d first", g_seqAt + 1, g_count);
            }
            if (g_seqAt >= 0 && g_res[g_seqAt].done) {
                if (!g_seqCard) {
                    seqOver();
                } else if (tourney::CardOver()) {
                    tourney::CardDone();
                    g_seqCard = false;
                    g_seqAt = tourney::CurrentCell();
                    g_layoutReset = true;
                    Logf("simul: one at a time: match %d", g_seqAt + 1);
                }
            }
            if (g_seqAt >= 0 && !g_seqCard) g_shown = g_seqAt;
        } else if (active > 0 && g_res[g_shown].done)
            for (int k = 0; k < g_count; k++) if (!g_res[k].done) { g_shown = k; break; }
    }
    {
        // Screen layout: the team result (every cell done) is one full view (cell 1's card, they're all the
        // same); with collapse on, a finished cell keeps its place for collapseDelay seconds (its card counts
        // down), then gives its room to the running ones.
        float tgt[kMaxMatches][4] = {};
        bool present[kMaxMatches] = {};
        if (g_selSplit && active == 0) {
            present[0] = true;
            tgt[0][2] = tgt[0][3] = 1.f;
        } else if (g_seqAt >= 0) {
            present[g_seqAt] = true;
            CellRectN(0, 1, tgt[g_seqAt]);
        } else {
            int order[kMaxMatches], n = 0;
            for (int k = 0; k < g_count; k++) {
                bool keep = !g_selSplit || !g_res[k].done || !g_collapse || g_roundOver ||
                            int(g_frames) - g_res[k].doneAt < g_collapseDelay * 60;
                if (keep) order[n++] = k;
            }
            for (int j = 0; j < n; j++) { present[order[j]] = true; CellRectN(j, n, tgt[order[j]]); }
        }
        UpdateRects(tgt, present);
    }
    for (int k = 1; k <= g_count; k++) {
        int i = (g_shown + k) % g_count;
        if (g_selSplit && g_res[i].done) {   // finished: results card, not stepped any more
            if (g_view == View::Split && SlotVisible(i)) CaptureCard(i);
            continue;
        }
        if (g_seqAt >= 0 && (g_seqCard || (i != g_seqAt && g_res[i].live))) continue;   // One at a Time: waits for its turn
        LARGE_INTEGER a, b, c;
        QueryPerformanceCounter(&a);
        StepMatch(i, word(2 * i), word(2 * i + 1), step);
        QueryPerformanceCounter(&b);
        if (i == 0 && g_selSplit) MaybeSaveBase();
        if (g_selSplit) TrackResult(i, inMatchFn(), g_winScreenFn && g_winScreenFn(i));
        FdNoteFight(i, inMatchFn() && !(g_winScreenFn && g_winScreenFn(i)));
        if (!g_ownData && !inMatchFn() && ended < 0) ended = i;
        // The second hidden match of the frame draws with the extra palette set.
        if (i != g_shown && g_view == View::Split) Capture(i, hiddenCaptured++ == 1);
        QueryPerformanceCounter(&c);
        g_tStep += QpcMs(a, b); g_tCap += QpcMs(b, c);
    }
    g_drawCell = (g_selSplit && (active == 0 || g_seqCard)) ? -1 : g_shown;
    // e180n: a tournament's card goes up in the step its last fight ends in. One step later, one picture of the cells
    // moving (or of the "waiting for the other matches" card, One at a Time) showed first.
    if (g_selSplit && g_roundOver && active > 0) {
        active = 0;
        for (int k = 0; k < g_count; k++) if (!g_res[k].done) active++;
        if (active > 0 && tourney::OneAtATime() && g_fightOver && g_seqAt >= 0 && g_res[g_seqAt].done && !g_seqCard) seqOver();
    }
    if (g_selSplit && active == 0) {
        if (g_gameOverAt < 0) {
            g_gameOverAt = int(g_frames);
            int w0 = 0, w1 = 0;
            for (int k = 0; k < g_count; k++) { if (g_res[k].winner == 0) w0++; if (g_res[k].winner == 1) w1++; }
            g_teamWinner = w0 > w1 ? 0 : w1 > w0 ? 1 : -1;
            g_final = w0 > 0 && w1 > 0 && g_followUpFn && !g_base.block.empty();
            if (g_roundOver) {
                int winner[kMaxMatches], health[kMaxMatches], endAt[kMaxMatches];
                for (int k = 0; k < g_count; k++) {
                    winner[k] = g_res[k].winner; health[k] = 0; endAt[k] = g_res[k].steps;
                    for (int r = winner[k]; r >= 0 && r < 6; r += 2) health[k] += g_res[k].hp[r];
                }
                g_final = g_roundOver(winner, health, endAt, g_count);
                g_cardDirty[kMaxMatches] = true;
            }
            Logf("simul: every match finished: %d - %d, %s", w0, w1, g_roundOver ? (g_final ? "tournament: next round" : "tournament over") : g_final ? "survivors on both teams: final match" :
                 g_teamWinner < 0 ? "draw" : g_teamWinner == 0 ? "team 1 wins" : "team 2 wins");
        } else if (g_final && (g_roundOver ? tourney::CardOver() : int(g_frames) - g_gameOverAt >= kGameOverFrames)) {
            int winner[kMaxMatches], health[kMaxMatches];
            for (int k = 0; k < g_count; k++) {
                winner[k] = g_res[k].winner;
                health[k] = 0;
                if (winner[k] >= 0) for (int r = winner[k]; r < 6; r += 2) health[k] += g_res[k].hp[r];
            }
            g_on = false;
            g_ownData = false;
            if (g_selSplit && g_ctx) g_ctx(-1);
            g_selSplit = false;
            InvalidateCaptures();
            g_drawCell = 0;
            g_shown = 0;
            bool restored = RestoreBase();
            CollectTextures(restored);
            if (g_roundOver) {
                Logf("simul: tournament: %s after %llu frames", restored ? "back to the select for the next round" : "select copy missing", (unsigned long long)g_frames);
                g_final = false;
                g_roundGo();
                return true;
            }
            bool taken = restored && g_followUpFn(winner, health, g_count);
            Logf("simul: final match: %s after %llu frames", !restored ? "select copy missing" :
                 taken ? "back to the select with the survivors" : "refused", (unsigned long long)g_frames);
            g_final = false;
            return true;
        } else if (g_roundOver ? tourney::CardOver() : int(g_frames) - g_gameOverAt >= kGameOverFrames) {
            // The game ends through one match: it resumes after its K.O. and plays the game's own win screen
            // and the collection's Versus results (1P side = team 1, 2P side = team 2), so keep a match the
            // winning team won — the result screen and the win tally then show the team result.
            int keep = 0;   // (a tournament ends with the final, always cell 1)
            for (int k = 0; k < g_count && !g_roundOver; k++) if (g_res[k].winner == g_teamWinner) { keep = k; break; }
            if (g_roundOver) {
                int ac = -1, as = 0;
                keep = tourney::EndCell(&ac, &as);
                if (ac >= 0) artrep::SetWinnerArt(g_art[ac][as]);
            }
            g_shown = keep;
            stop("game over", keep);
            g_endedByGameOver = true;
            return true;
        }
    }
    if (g_view != View::Split) InvalidateCaptures();
    if (g_selSplit && g_ctx) g_ctx(g_live);   // the live match's context for OnRender (overlays, skins)
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&fq);
    {
        static double sumAll = 0, maxAll = 0;
        const double all = double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(fq.QuadPart);
        sumAll += all; if (all > maxAll) maxAll = all;
        if (g_frames % 600 == 599) {
            const double steps = g_tStep - g_tSwap;   // (StepMatch includes the swap)
            Logf("simul: frame %llu: %d matches - per frame avg ms: all %.2f (max %.1f) = swaps %.2f + game steps %.2f + "
                 "captures/results %.2f%s | fighter data swaps: fast %ld, full %ld, slice mismatches %ld",
                 (unsigned long long)g_frames, g_count, sumAll / 600, maxAll, g_tSwap / 600, steps / 600, g_tCap / 600,
                 g_ownData ? " (own fighter data)" : "", g_fdFast, g_fdFull, g_fdMiss);
            sumAll = maxAll = 0; g_tSwap = g_tStep = g_tCap = 0;
            g_fdFast = g_fdFull = 0;
        }
    }
    g_frames++;
    if (ended >= 0) stop("left the fight", ended);
    return true;
}

}  // namespace simul
