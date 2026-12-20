// Per-player character-select cursor colours.
// The select screen's cursor art lives in four textures (found via the F10 dump):
//   0x813 (64x64)   "1P"/"2P" trail tags + colour bars    (magenta = P1 side, cyan = P2 side)
//   0x814 (64x64)   P1 cursor glow ring (magenta)
//   0x815 (64x64)   P2 cursor glow ring (cyan)
//   0x816 (128x128) UI atlas: 1P/2P tags, colour swatches
// Update() recolours the magenta parts for the P1 side's current picker and the cyan parts for the
// P2 side's, keeping each pixel's brightness, whiteness and alpha. Players 1 and 2 keep the original art.
#pragma once
#include <cstdint>
#include "gfx.h"

namespace cursor {

// RGB colours per player (index 0..5). Players 1/2 (index 0/1) are ignored: original art is used.
void SetColor(int player, uint8_t r, uint8_t g, uint8_t b);

// Player colour as ARGB (alpha FF), for overlay drawing.
uint32_t ColorArgb(int player);
// The same for a real player number (no Simultaneous remap), e.g. for menus outside MvC2.
uint32_t ColorArgbReal(int player);

// The game's P1 cursor ring art (texture 0x814, as captured on entering select) as a glow in the
// player's colour, premultiplied by alpha (for additive drawing; alpha set to FF).
// Returns false until the original has been captured.
bool RingImage(int player, gfx::Image* out);

// The game's trail-tag texture (0x813, original art) rebuilt so both tag columns show player A's tag
// in rows 0..31 and player B's in rows 32..63 (number + colour; players 1/2 keep the original art).
// Each 3D ring segment spans one texture period, i.e. shows one A tag and one B tag.
// Returns false until the original has been captured.
bool TagImage(int playerA, int playerB, gfx::Image* out);

// Simultaneous select: per-match state (0..2). Player numbers passed in are mapped through
// input::RealPlayer, so a cell's virtual players 1 / 2 get their real colours and digits.
void SetInstance(int k);

// Player (0..5) currently driving the real cursor of a side, as last applied by Update().
int Actor(int side);

// Call every frame on the game thread after the MvC2 step.
//   inSelect: character select is active
//   actor0/actor1: player (0..5) currently picking for the P1 / P2 side, or -1
void Update(bool inSelect, int actor0, int actor1, void (*log)(const char*));

}  // namespace cursor
