// Addresses and layouts for MARVEL vs. CAPCOM Fighting Collection (Steam build 18370838, exe 1.0.0.4).
// All of these were found and verified live; see NOTES.md. The image base is fixed at 0x140000000.
#pragma once
#include <cstdint>
#include <cstddef>

namespace game {

// Globals (absolute addresses inside the exe image).
constexpr uintptr_t kMachinePtr   = 0x140ACD3A0;  // -> arcade machine object (0x140AC6D40)
constexpr uintptr_t kTeamTablePtr = 0x142EDF628;  // -> MvC2 team table
constexpr uintptr_t kModePtr      = 0x142EDF580;  // -> MvC2 mode bytes [0..4]
constexpr uintptr_t kSessionPtr   = 0x142E10B98;  // rollback session (non-null = online)
constexpr uintptr_t kMvc2Step     = 0x140607D60;  // MvC2 per-frame step function
constexpr uintptr_t kMvc2Render   = 0x140607B30;  // MvC2 render callback (jmp FUN_140843EB0 frame submit)
constexpr size_t    kMachRender   = 0x18;         // machine slot holding the render callback
constexpr int       kGameIdMvc2   = 7;

// Machine object.
constexpr size_t kMachStep   = 0x10;   // void (*)(void), called once per emulated frame
constexpr size_t kMachGameId = 0x54;
constexpr size_t kMachCur    = 0x218;  // uint32 cur[4]  (P1, P2, ...)
constexpr size_t kMachPrev   = 0x228;  // uint32 prev[4]

// Team table: side s's characters are pointers at kTeamFirst + s*kSideStride + k*8 (k = 0..2).
// Entry k = 0 is always the current point character (the game reorders the table on tags).
constexpr size_t kTeamFirst  = 0x20;
constexpr size_t kSideStride = 0x18;

// Character object (one per team member, 0x738 bytes).
constexpr size_t kCharActive   = 0x000;  // 1 while on screen
constexpr size_t kCharId       = 0x001;  // original MvC2 character id
constexpr size_t kCharSide     = 0x002;  // 0 = P1, 1 = P2
constexpr size_t kCharOrder    = 0x569;  // live team order, 0 = point
constexpr size_t kCharPickSlot = 0x56A;  // fixed pick order 0..2 (who picked it)
// u16 health (full = 0x90) and red (recoverable) health. Verified in Versus 2026-11-18: partners at 0
// vanish from the HUD and can't be tagged / called; the point's KO then ends the match.
constexpr size_t kCharHealth    = 0x578;
constexpr size_t kCharRedHealth = 0x57C;

// MvC2 main state block and per-side data (stride 0x738 between P1 and P2).
constexpr uintptr_t kStatePtr     = 0x142EDF560;  // -> MvC2 main state block
constexpr size_t    kSideBlockStride = 0x738;
// Character select: number of picks completed on this side (0..3). It increments after the assist
// type is confirmed, so while choosing it equals the index of the pick in progress.
constexpr size_t    kPickCount    = 0x3DEA;       // + side * kSideBlockStride

// Character select (offsets in the MvC2 state block).
constexpr size_t kCursorX        = 0x33A0C;  // + side (u8 grid x)
constexpr size_t kCursorY        = 0x33A0E;  // + side (u8 grid y)
constexpr size_t kCharRecBase    = 0x3DB8;   // character record = state + base + (side + pick*2) * 0x738
constexpr size_t kRecColorSet    = 0x6C1;    // colour set 0..5 (loader copies its 8 palettes at match load)
constexpr size_t kRecCharId      = 0x001;    // current/chosen character id (follows the cursor while picking)
constexpr size_t kRecAssistType  = 0x655;    // 0 = alpha, 1 = beta, 2 = gamma
constexpr uintptr_t kDefaultAssistTable = 0x140AACA28;  // u8 per character id

// Select grid (8x8, corners cut): character id per cell, -1 = empty. [y][x]
// Character-select standing previews (256x256 VQ, fmt 0x300), one table for all characters
// (FUN_140616960): src = gfx[8] + int([kSelObjPtr]+0x94) - 0xBD20000 + idx*0x4800,
// idx = char < 0x1B ? char : char - 3 (ids 0x18..0x1A don't exist).
constexpr uintptr_t kSelObjPtr      = 0x142EDF580;
constexpr size_t kPreviewSize       = 0x4800;

// Taunt animation (group, anim) per character id 0x00..0x3A (src\tools\tauntscan.ps1 -> dumps\taunts.txt);
// {-1, -1} = unknown. Played on the select screen once a team's picks are all entered.
constexpr int kTaunt[0x3B][2] = {
    {20, 6}, {21, 7}, {20, 5}, {20, 5}, {20, 3}, {20, 16}, {19, 4}, {20, 0},   // 00-07
    {20, 5}, {20, 7}, {20, 22}, {20, 4}, {21, 30}, {20, 2}, {20, 2}, {20, 2},   // 08-0F
    {20, 2}, {20, 2}, {21, 7}, {21, 31}, {19, 9}, {20, 2}, {20, 4}, {20, 2},   // 10-17
    {-1, -1}, {-1, -1}, {-1, -1}, {20, 7}, {20, 2}, {20, 2}, {20, 6}, {20, 3},   // 18-1F
    {20, 6}, {20, 2}, {20, 0}, {21, 14}, {20, 2}, {20, 15}, {-1, -1}, {20, 4},   // 20-27
    {20, 4}, {21, 17}, {20, 3}, {20, 2}, {19, 1}, {20, 0}, {20, 3}, {21, 37},   // 28-2F
    {21, 56}, {20, 3}, {20, 2}, {20, 3}, {21, 30}, {20, 4}, {19, 0}, {20, 4},   // 30-37
    {20, 2}, {20, 0}, {20, 0},                                                   // 38-3A
};

constexpr int kGridW = 8, kGridH = 8;
constexpr int kGrid[kGridH][kGridW] = {
    {  -1, 0x20, 0x1C, 0x26, 0x08, 0x0A, 0x36,   -1},   // (3,0) = M. Bison (was -1: unselectable)
    {  -1, 0x11, 0x02, 0x15, 0x06, 0x2C, 0x2E,   -1},
    {0x27, 0x10, 0x00, 0x14, 0x16, 0x07, 0x2F, 0x32},
    {0x21, 0x1E, 0x01, 0x13, 0x17, 0x09, 0x28, 0x35},
    {0x25, 0x37, 0x04, 0x12, 0x0B, 0x0C, 0x29, 0x31},
    {0x23, 0x22, 0x03, 0x1F, 0x0F, 0x0E, 0x39, 0x2B},
    {  -1, 0x24, 0x05, 0x38, 0x2D, 0x0D, 0x33,   -1},
    {  -1, 0x3A, 0x1D, 0x1B, 0x30, 0x2A, 0x34,   -1},
};
// Virtual cursor start cells for players 3..6 (Hayato, Captain America, B.B. Hood, Dr. Doom).
constexpr int kVStart[4][2] = {{3, 4}, {4, 4}, {3, 5}, {4, 5}};

// Collection app object (MvC2 renderer side). Texture table: engine texture object per texture id.
constexpr uintptr_t kAppPtr   = 0x140ACD3A8;   // -> app object
constexpr size_t    kTexTable = 0xD0500;       // + id*8 -> engine texture object (ids 0..0xFFF)

// Input word bits (collection format, as written into cur[]).
enum : uint32_t {
    kUp = 0x10, kRight = 0x20, kDown = 0x40, kLeft = 0x80,
    kA1 = 0x0200, kA2 = 0x0800, kHP = 0x1000, kHK = 0x2000, kLK = 0x4000, kLP = 0x8000,
};

}  // namespace game
