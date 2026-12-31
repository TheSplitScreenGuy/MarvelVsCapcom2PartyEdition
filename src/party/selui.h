// Draws the virtual cursors of players 3..6 on the character-select screen (render callback):
// ring around the hovered cell, "3P".."6P" tag, compact alpha/beta/gamma menu, locked state.
#pragma once
#include <cstdint>

namespace selui {

// Call from the render hook after the original render, on the game thread.
void BossMark(float x, float y, float px);   // Boss Clash: a crown on an upright BOSS plate; xr = right edge, y = the crown's top (NDC), px = font pixel
void KeepFace(int r);   // copies record r's life bar picture for the Hero Clash results table (during the fight)
void Draw();

// Simultaneous select: one overlay state per match (0..2); textures it creates land in the current
// match's texture table.
void SetInstance(int k);

// Match Type "Player Assists": the player (0..5) whose button called side's latest assist, or -1 to
// clear. While set to a player 3..6, the "1P"/"2P" arrow over that side's incoming assist is drawn as
// "3P".."6P" in the player's colour.
void SetAssistCaller(int side, int player);

// 5x7 pixel-font text (capitals, digits) with its top-left at (ndcX, ndcY) of the MvC2 frame; px = font
// pixel size in window pixels (1920x1080 frame). Width of one character = 6 * px. Records overlay quads.
void Text(float ndcX, float ndcY, const char* s, float px, uint32_t argb);
// The font's 7 rows ("X" = lit) for a character, or nullptr (drawn as a blank). Also used by menuovl.
const char* const* GlyphRows(char c);
// Simultaneous game end: the winner screen says "TEAM n WINS" instead of the game's "1P / 2P WIN".
void SetTeamWin(bool on);
void SetChampion(int player, int side);   // with SetTeamWin: "nP WINS" for this real player (0..5) of side 0 / 1; -1 = off
// Hero Clash: the winner screen shows the one winning player ("nP / WINS", only their portrait).
void SetPlayerWin(bool on);
void SetVanillaWin(bool on);
void SetWinStyle(bool on);     // test until approved: MvC2-style "nP WIN" (the game's own WIN letters kept)   // test: the game's own win logo (no "nP WINS" / results drawn)
// Skin panel size factor (Simultaneous split cells are drawn at about half size: ~1.7). 1 = normal.
void SetPanelBoost(float f);
// The current instance (Simultaneous cell) has shown the winner screen since its select (fight over,
// e.g. time over: simul's fallback when no K.O. was seen).
bool WinnerScreenSeen();
// Hero Clash's results table (place, life left, damage taken) was drawn in the last half second.
bool ClashTableShown();
void SetLog(void (*log)(const char*));
// A new game was launched (settings panel / MvC2 restart): every instance forgets the last select's
// fly-in state, cached ring / preview spots and hovers (the overlay may never see a frame without a select).
void NewGame();
// Party Edition Arcade's character select is on screen (party.cpp, each frame before Draw): the game's one-player
// camera (panned off to one side, the sphere's right part cut off) is put back to the centred Versus camera.
void SetArcadeCamera(bool on);
void SetArcadeTeam(int heroes);   // Party Edition Arcade: heroes on the players' team (its picture is on every end screen); 0 = not Arcade

}  // namespace selui
