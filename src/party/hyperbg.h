// Hyper background (the blue screen behind a hyper combo; TheSplitScreenGuy 2026-12-04).
//
// While S+0x3D50 != 0 the game stops drawing the stage. The frame's first 3D block (everything before the
// first flat projection) is then the hyper background: black at first, then a box of five planes (ceiling
// C5A, floor C52, walls C61, kind 0x2003) with vertex colour FF0000FF and a blue-grey fog (kind 6).
// Settings (party.ini [gfx], editor Game settings):
//   hyperBg       0 game default (blue), 1 Party Edition (default: tinted in the colour of whoever did the hyper),
//                 2 no effect (the stage stays: the last normal frame's stage block, aimed with the live camera)
//   hyperBgClash  the same for Hero Clash (default 2 "no effect" since 2026-12-17, TheSplitScreenGuy: so the stages' hyper effects show;
//                 it was parked 2026-12-04 with known bugs)
//   hyperBgTeam   the same for Team Play and Arcade's Team Brawl (user 2026-12-26; default 2: Hero Clash with teams)
//   hyperBgSolo   used instead of hyperBg while only one person plays, the rest CPU (user 2026-12-26; default 0 = game blue)
// A skin can override it ("hyperBg" in its file: game / player / color + "hyperColor" / none).
#pragma once
#include <cstdint>
#include <vector>

namespace hyperbg {

enum Mode { kGame = 0, kParty = 1, kNone = 2 };
void SetMode(int mode);
void SetClashMode(int mode);
int ModeSetting();
int ClashModeSetting();
void SetTeamMode(int mode);
int TeamModeSetting();
void SetSoloMode(int mode);
int SoloModeSetting();
// The hyper effect's other pieces, each on / off (TheSplitScreenGuy 2026-12-09: "a setting for each hyper combo effect"), bits:
// party.ini [gfx] hyperParts / hyperPartsClash / hyperPartsTeam (default 15 = all on). Dropped while the hyper background is up, in
// any mode (No effect always drops the beams and the far glow).
enum Part { kBeams = 1, kGlow = 2, kStreaks = 4, kSpin = 8, kAllParts = 15 };
void SetParts(int mask);
void SetClashParts(int mask);
int PartsSetting();
int ClashPartsSetting();
void SetTeamParts(int mask);
int TeamPartsSetting();

// party.cpp: the colour (0xRRGGBB) of the player behind fighter record rec (0..5).
void SetColorFn(uint32_t (*fn)(int rec));
void SetLog(void (*log)(const char*));

// Game thread, per drawn match slot (with shadow / atmos snapshots): hyper flag, who did it, the mode.
void TakeSnapshot(int slot, bool valid);
// After TakeSnapshot: the stage is really replaced by a hyper background now (false with "no effect").
// shadow / atmos use it instead of the raw flag.
bool StageHidden();
// The game's own black screen is up in this slot (Raging Demon that connected, 2026-12-26): only the sparks and the HUD
// are in the frame, so every pass leaves it alone. BlackScreenNow reads the game's state (game thread), BlackScreen(slot)
// the last snapshot (draw thread).
bool BlackScreenNow();
bool BlackScreen(int slot);
// "No effect": how many commands at the start of the slot's last Rewrite output are the replayed (cached) base-stage
// block; 0 when the frame wasn't spliced. The custom stage drops every 3D draw in it (TheSplitScreenGuy 2026-12-07: Training
// pieces flashed in during hypers on a custom stage).
int SplicedCount(int slot);

// Draw thread: rewrites the frame's commands for slot 0..3. Returns false to leave them as they are.
bool Rewrite(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes,
             int& outCount);

}  // namespace hyperbg
