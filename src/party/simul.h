// Simultaneous match type - research prototype (2026-11-18).
//
// MvC2's whole simulation state is one block: machine+0x1B0 (pointer, = [0x142EDF560]) / machine+0x1B8
// (size, 0x33B18). The collection's own rollback netcode saves / restores exactly this block
// (GGPO callbacks FUN_140119380 / FUN_140118fa0 -> FUN_1401188c0 / FUN_140118310), so the step is a
// function of (block, input words) plus data loaded at match start. Several matches can therefore run in
// one process by keeping one copy of the block per match and swapping it in around each step.
//
// Prototype controls (in a match, party mode):
//   F4        fork: copy the running match into a second match and run both every frame (or stop).
//             Match 1 = players 1/2 (P1 / P2 sides), match 2 = players 3/4, direct control.
//   F3        show the other match (the one stepped last is the one drawn).
//   Shift+F4  self-test: determinism + isolation (runs ~270 extra steps in one frame, logs the result).
#pragma once
#include <cstdint>
#include <vector>

namespace simul {

// Runs one MvC2 step on the live state (the caller's KillFillers + original step). simul writes the
// machine's cur[0..1] / prev[0..1] words for the match first.
using StepWith = void (*)();
// Input word of player p (0..5), 0 if not connected.
using PlayerWord = uint32_t (*)(int p);

void SetLog(void (*log)(const char*));
// The raw MvC2 render callback (machine+0x18 original), used to record the hidden match's commands.
void SetRender(void (*raw)());
// Stage music (music.cpp): sees every BGM op (0 stop / 1 play / 2 volume) of the visible match before it is
// queued, may change a / b / c; false = drop it. Installs the sound-queue replacement if not done yet.
void SetBgmFilter(bool (*fn)(uint32_t op, uint32_t& a, uint32_t& b, uint32_t& c));
void SetHiddenBgm(void (*fn)(uint32_t a, uint32_t b, uint32_t c));   // told about a dropped "play music" of a match that isn't the shown one
// Split layout: 0 = side by side, 1 = stacked, 2 = grid (3 matches: 2 on top, 1 below); letterbox keeps
// each match's 4:3 shape (else stretch).
void SetLayout(int layout, bool letterbox);
// Select split: drop a finished match's cell so the running ones get its room (default on; party.ini
// [simul] collapse). The team result is always one full view.
void SetCollapse(bool on);
bool Collapse();
// With collapse: seconds a finished match's results card stays (counting down) before its view goes
// (0..10, party.ini [simul] collapseDelay, default 10), and whether the views move smoothly (collapseAnim).
void SetCollapseDelay(int seconds);
int CollapseDelay();
void SetCollapseAnim(bool on);
bool CollapseAnim();
// Fighters per side in each cell (Heroes per Player) - the results card shows the winner's whole team.
void SetCellTeamSize(int n);
// The players (0..5) on the left / right side of cell k (default 2k and 2k + 1): labels and results cards.
void SetCellPlayers(int k, int left, int right);
int CellPlayer(int k, int side);
// Knockout tournament (tourney.h): over() when every cell is finished, true = another round follows: after the card the
// split ends, the select screen as saved at the split comes back and go() is called. While set, finished cells stay on
// screen, the cells are always 2 on top and 1 below, and the card shows tourney's texts. nullptr = off.
// (endedAt = steps the fight took; fight = One at a Time: a fight that isn't the round's last one is over)
void SetRoundHooks(bool (*over)(const int* winner, const int* health, const int* endedAt, int cells), void (*go)(),
                   void (*fight)(int cell, int winner, int health, int steps) = nullptr);
void SetStaleHook(bool (*stale)());   // true = the running split belongs to a game that is over: none of it is drawn any more
const uint32_t* CellArt(int k, int side, int hero = 0);   // the winner portrait of a finished cell's hero (0 = the first) (256x256, rows bottom-up), nullptr = none
bool CellDone(int k);       // finished (its card shows)
bool CellFighting(int k);   // its fight has begun and isn't over
bool CellState(int k, int hp[2], int* winner);   // health per side now; winner -1 while it runs (or a draw); false = no cell k
// Diagnostic: log which MvC2 memory pages a match load changes (party.ini [simul] arenadiff=1).
void SetArenaDiff(bool on);

// Changes a side's word right before a match's step, with that match's state live (one-button moves). player = p of PlayerWord.
void SetWordFilter(uint32_t (*fn)(int player, int side, uint32_t w));

// Called at the top of OnStep. Handles the hotkeys and, while the prototype is running, steps every
// match itself and returns true (the caller then skips its own routing + step for this frame).
// connected(p): player p (0..5) has a controller; players 5/6 connected at fork time = 3 matches.
bool Frame(bool (*inMatch)(), StepWith step, PlayerWord word, bool (*connected)(int));

bool Active();
// Draw thread hook: fn runs right before the recorded commands are drawn (not while the split view draws).
// Installs the render detours if needed; false if they couldn't be installed.
bool SetDrawFilter(void (*fn)());
bool Drawing();   // the draw thread is inside the draw-command executor now (render hooks installed)
void GrowArena(); // game thread, every step: grows the renderer's per-frame vertex arena (party.ini [gfx] vertexArenaMB)
long long FrameBudget();   // bytes of command data a frame can hold with the arena as it is now (1450 KB at the game's 2 MB)
// Draw thread hook that rebuilds a frame's commands into its own buffer (sprite shadows): called for every
// draw (after the draw filter) with slot = the Simultaneous match whose captured commands are drawn (0..2) or
// 3 = the game's own recorded frame; true = draw out[0..outBytes) / outCount instead (the game's buffer is
// not changed). snapshot(m, valid) is called on the game thread after a hidden match's capture (its state is
// live then). Installs the render detours if needed.
using CmdRewrite = bool (*)(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out,
                            int& outBytes, int& outCount);
bool SetCmdRewrite(CmdRewrite fn, void (*snapshot)(int m, bool valid));
// Before drawing flat overlay quads after the game's frame: re-emit the frame's final blend / shading /
// list-type state (as the Simultaneous labels do).
void RestoreOverlayState();
// Ends a running split now (game thread), e.g. when the player leaves for a new launch: the shown match's
// state is kept, the rest is dropped.
void Abort(const char* why);
// Simultaneous "Single Hero": as soon as a fight is running, split it into `matches` pair matches
// (match k = pick slot k of both teams, players 2k+1 / 2k+2; the others held at 0 health, pick slot k
// tagged in automatically).
void RequestPairs(int matches);

// Select split (Simultaneous): split at the start of character select; every match then runs the mod's
// party select for its pair and loads its own characters. splitStep(k) runs match k's whole step (it
// writes the cur words), context(k) switches input remap + select-module instances to match k (-1 = off),
// extras(k) draws match k's select overlays / skins after its render.
void SetSelectHooks(void (*splitStep)(int), void (*context)(int), void (*extras)(int));
void RequestSelectSplit(int matches);
bool SelectSplit();
bool SelectCopyPending();   // the split's copy of match 1's select (for a final match) is still to be taken
int LiveMatch();
int FirstRunningCell();   // the first cell whose fight isn't finished yet (0 when none, or no split): stage triggers follow it
// Round flow (select split): when every cell is done and both teams won at least one cell, followUp is
// asked with each cell's winner side (0 / 1, -1 draw) and the winner's health. Returning true = a
// follow-up match is wanted: the split ends and the game goes back to the select screen as it was when
// the split began (saved then, with its own textures), with no cell context; the caller presets the picks.
// Returning false (or no hook) ends the game through one cell as usual.
// True from the moment a select split's game ended through one of its cells (every cell done, no final
// match) until the next split: the match on screen is then the whole game's end.
bool EndedByGameOver();
// winScreen(k): cell k has reached its winner screen (its fight is over without a K.O. seen, e.g. time
// over) — the cell is then finished like after a K.O.
void SetWinScreenHook(bool (*winScreen)(int cell));
void SetFollowUpHook(bool (*followUp)(const int* winner, const int* health, int cells));
// Cell k's six heroes (record order: side + 2 * pick) as its fight ended, for the followUp hook: health, red
// (recoverable) health, place in the team (0 = on point), assist type. False = no such cell.
struct CellHero { uint16_t hp, red; uint8_t order, assist; };
bool CellHeroes(int cell, CellHero out[6]);

// Better: arm before the match loads. At the match setup each pair match is created with its own pick
// slot already on point (no tag). Call BeforeStep / AfterStep around the normal MvC2 step.
void ArmPairs(int matches);   // 0 = disarm
void BeforeStep(bool (*inMatch)());
void AfterStep(StepWith step, bool (*inMatch)());
// Call from the render hook after the original render: draws the shown match's player labels.
void AfterRender();
void BeforeRender();   // before the original render (diagnostics)
int  Shown();   // index of the match currently drawn (0 / 1)

}  // namespace simul
