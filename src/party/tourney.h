// Knockout tournament (TheSplitScreenGuy 2026-12-29, e180): Versus Settings "Tournament" = Knockout, Simultaneous 3 vs 3 only.
// Six fighters, empty seats are the CPU's. Round 1 = the three usual matches at once. The two winners with the least
// health left fight the semifinal while the one with the most waits; the final is the waiting one against its winner.
// Every fight starts with full health and the heroes stay the same. A draw is fought again (that pair only).
// Losers bracket (a setting of its own): round 1's losers play on at the same time, the two who lost most clearly next to the
// semifinal, the third (whose opponent had the least health left) waits for their winner; that fight runs next to the final.
// This file keeps the bracket and draws its graphics; simul.cpp runs each round as a select split of 1..3 cells and
// party.cpp connects the two.
#pragma once
#include <cstdint>

namespace tourney {

// Round 1, players 1 v 2, 3 v 4, 5 v 6; who is a player and who the CPU is read here. robin = round robin (robin.h), five rounds of
// three fights through the same functions. oneByOne = a round's fights are loaded together as always, but played one after another,
// full screen (simul.cpp keeps the others waiting), with the card after each one.
void Start(int heroes, bool losers, bool robin = false, bool oneByOne = false);
void Stop();
bool On();                  // a tournament is being played, or its result still shows
bool TakeNext();            // read once: the select split about to start is this tournament's next round
void WantNext();
int  Stage();               // 0 none, 1 round 1, 2 semifinal, 3 final, 4 over
int  Cells();               // matches fought now
int  Player(int cell, int side);   // real player 0..5

// The matches fought now are all over: winner side per cell (-1 = draw), the winner's health, and when each one ended.
// True = there is another round to fight (Stage / Cells / Player are already the new round's).
bool RoundOver(const int* winner, const int* health, const int* endedAt, int cells);
int  LosersWinner();        // -1 = none (yet)
bool Robin();
bool OneAtATime();
int  CurrentCell();         // One at a Time: the cell being fought, or about to be
// One at a Time: a fight that isn't the round's last one is over (CurrentCell is the next one's from here on); the last one ends the
// round (RoundOver). The card comes up in both cases; CardDone = it is over and the next fight starts.
void FightOver(int cell, int winner, int health, int steps);
void CardDone();
void SetRepick(bool on);     // round robin: everybody picks a new team before every round
bool Repick();
// hands in the portrait of player p's hero (0 = point) for the cards: menuovl slot p + 6 * hero; nullptr = none.
void SetPortrait(int p, int hero, const uint32_t* rgba);
bool TakeFirst();           // true once per tournament, at its first card: the picks and portraits are kept then
int  EndCell(int* artCell, int* artSide);   // the match the game ends through; artCell >= 0 = the champion's portraits come from there
int  Champion(int* side);   // real player 0..5 and the side of the last match they won on, -1 = not decided

// Texts for the card between rounds (capitals: the pixel font). line(i) = nullptr after the last one.
const char* CardTitle();
const char* CardLine(int i, uint32_t* argb);
uint32_t CardColor();
float CardTime();           // seconds since the card went up
bool CardOn();              // a round has just ended: DrawBracket shows
bool CardOver();            // it has shown long enough: a 10 second countdown to the next match, Start on any controller begins it now
const char* CoverTitle();   // the loading screen into the next round
const char* CoverSub();

// Overlay graphics (menuovl, inside the caller's Begin / End). hp = health per cell and side now, done = finished cells.
void DrawPanels(const int hp[3][2], const int winner[3], bool fighting);   // round 1: the two free bottom corners
void DrawTags();                                                           // one full screen fight: under the life bars
// Between rounds, full screen (2026-12-29: "shows the players being crossed off and moving up in the bracket"): an arena with
// a crowd, every player's portrait in the bracket (menuovl image slot = player); plays from the last RoundOver on.
// Look since 2026-12-29 ("Comic Splash", chosen by TheSplitScreenGuy from previews): no crowd; cards in the players' colours with
// an arrow end, "K.O." stamps, a ray burst behind the trophy. The timing and the positions in the flow are the same.
void DrawBracket();
void DrawResults(float x0, float y0, float x1, float y1, float t);         // Versus results: champion + bracket
// The full screens that cover loading into the next match (inside the caller's Begin / End). t = seconds it has been up,
// in / out 0..1 = how far it has arrived / is leaving.
// The tournament's SEMIFINALS / FINALS card: the next match as a "VS" splash with both portraits. False = nothing drawn
// (no such round is next, or a drawn match is fought again): the caller shows the REMATCH card.
bool DrawCover(float t, float in, float out);
// The REMATCH card of every mode: the same family in one colour (hue 0..1), no portraits, bracket or trophy.
void DrawRematchCard(const char* title, const char* sub, float hue, float t, float in, float out);

}  // namespace tourney
