// Sprite-shaped character shadows (2026-11-23).
//
// Instead of the game's round ground shadow under each fighter (3D quads, texture 0xC67, after the first
// flat HUD block of the frame's draw commands), every fighter gets a shadow made from its current sprite:
// copies of its sprite tiles (prim 0x4000, palette = record +0x172 bank + 1) drawn black and translucent,
// flattened onto the ground line and slanted away from a fixed light (high up, in front, a little to the
// left), inserted right before the frame's first sprite tile so they lie behind every sprite. The shadow
// shrinks and fades as the fighter rises (record +0x54 height over its floor +0x574).
//
// The frame's commands are rebuilt on the draw thread into a buffer of our own (simul's command rewrite
// hook: the game's buffer is left untouched, the draw is pointed at the copy). The ground point and the
// feet are found by projecting the fighter's world x / y through the stage camera recorded in the same
// frame, so it follows the Hero Clash zoom (ZoomFrame runs first) and works for every Simultaneous cell
// (each capture takes its own fighter snapshot).
//
// Style 2 (2026-11-24, default): the sprite is projected onto the stage's own 3D geometry instead (floor,
// steps, walls, props) with a directional light: the stage triangles are in the same frame's commands
// (prims 0x2000 strips / 0x2001 lists in world space), the decals are clipped per sprite tile on the CPU and
// drawn as prim 0x2003 right after the stage (depth tested). See shadow.cpp "Style 2".
//
// party.ini [gfx] shadows = 2 projected on the stage (default) / 1 flat sprite shadows / 0 the game's own;
// editor Game settings.
#pragma once
#include <cstdint>
#include <vector>

namespace shadow {

void SetLog(void (*log)(const char*));
void SetStyle(int style);  // 0 the game's round shadows, 1 flat sprite shadows, 2 projected onto the stage
int Style();
// Moving stages (river raft, glacier; style 2): 0 the fixed light, 1 the sun turns with the scenery,
// 2 turns but mirrored so shadows always fall behind the fighters. party.ini [gfx] shadowFollow (default 1).
void SetFollow(int mode);
int Follow();
// Secondary shadows from the special-move lights: darkness in percent, 0 = off .. 200 (100 = default).
// party.ini [gfx] moveShadows; editor Game settings "Effect shadows".
void SetMoveShadows(int pct);
int MoveShadows();
// The frame's room for the shadow block this frame (bytes; party.cpp: the game's frame limit minus the frame so far).
// Secondary shadows that would go past it are left out (TheSplitScreenGuy 2026-12-07: big hyper frames on Rimeforge).
void SetBlockBudget(long long bytes);
int TakeSecondaryCuts();   // how many were left out since the last call
void SetOccMerge(bool on);    // [debug] shadowOccMerge=0: the old one-by-one cutting (speed comparison)
void SetCullCheck(bool on);   // [debug] shadowCullCheck: logs whether culled and unculled builds match
void SetCull(bool on);     // early culling of receivers / floor pieces that can't take a fighter's shadow (default on)
void PerfDetail(char* out, int n);   // the shadow pass's breakdown since the last call (draw thread; resets)
// Insert key "vanilla look": no rewrite at all while on (the game's own round shadows), not saved.
void SetBypass(bool on);
inline void SetSprite(bool on) { SetStyle(on ? 2 : 0); }
inline bool Sprite() { return Style() != 0; }
// Debug: Ctrl+F8 cycles the look (normal / plain shifted copies / opaque black / translucent colour),
// Shift+F8 dumps the next rewritten frame to logs\cmds_shadow.txt (+ the fighters' anchors in party.log).
void CycleDebug();
void RequestDump();
void RequestGeoBurst(int n);   // geometry only, n frames in a row: logs\stage_XX_verts_bK.csv
// Ctrl+Shift+F8: log the stage's model placements for 7200 frames (every 2nd) to logs\motion_XX.csv.
void RequestMotionLog(int seconds = 0);   // 0: 120 s

// Game thread: remember the fighters of the state that was just recorded. slot 0..2 = Simultaneous
// match index (its capture), kLive = the frame the game's own render recorded. valid = false clears it.
constexpr int kLive = 3;
void TakeSnapshot(int slot, bool valid);

// Draw thread: rebuild the commands (buf, bytes, count) with sprite shadows into out (outBytes used) / outCount.
// False = nothing to change (draw the original).
bool Rewrite(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes, int& outCount);
// Team Play arrows: measure each fighter's sprite top on the live frame (draw thread) while on; SpriteTop = its highest
// NDC y, false when not seen in the last 150 ms.
void SetMeasureTops(bool on);
bool SpriteTop(int rec, float* ndcY);

}  // namespace shadow
