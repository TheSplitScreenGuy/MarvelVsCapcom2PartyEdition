// Round robin tournament (TheSplitScreenGuy 2026-12-29: "everyone versus everyone"): six players, 15 fights, five rounds of three. Everybody
// fights in every round, 1 point for a win, nothing for a draw. Level on points: the fights between the level players decide,
// then the health left over all fights, then the shorter fights. This file keeps the results; tourney.cpp runs the rounds through
// it, robinart.cpp draws the screens.
#pragma once
#include <cstdint>

namespace robin {

constexpr int kPlayers = 6, kRounds = 5, kPairs = 3;
enum Why { kByPoints, kByHeadToHead, kByHealth, kByTime };   // what put a player above the one below

struct Row {
    int player = 0;          // 0..5
    int wins = 0, losses = 0, draws = 0;
    int health = 0;          // percent left, all fights added up
    int rank = 0;            // 1..6
    Why why = kByPoints;     // why this row is above the next one (kByPoints = more wins)
};
struct Result {
    int p[2] = {-1, -1};     // left / right player
    int winner = -2;         // -2 not fought yet, -1 draw, 0 / 1 = side
    int health = 0;          // the winner's, percent
    int steps = 0;           // how long the fight took
    bool fresh = false;      // ended with the last card
};
struct State {
    bool oneByOne = false;   // One at a Time, else three fights at once
    int round = 0;           // the round being fought or coming next, 0..4 (kRounds = all over)
    int doneFights = 0;      // 0..15
    int next = 0;            // One at a Time: the pair (0..2) of `round` that is being fought or comes next
    Result fight[kRounds][kPairs];
    Row now[kPlayers], before[kPlayers];   // the standings, first place first; before = without the fresh results
};

void Start(bool oneByOne);
const State& Get();
int  Pair(int round, int pair, int side);
void NewCard();                                          // forgets which results were fresh
void Record(int round, int pair, int winner, int healthPercent, int steps);
void SetNext(int round, int pair);
int  Order(int round, int i);                            // One at a Time: the i-th fight of a round (nobody fights twice in a row)
int  FightNumber(int round, int pair);                   // 1..15 in the order played
int  Champion();                                         // -1 until every fight is over

// robinart.cpp (menuovl, inside the caller's Begin / End). t = seconds since the card came up.
float CardReady();                                       // the animation is over: the countdown starts
void DrawStandings(float t, float countdownLeft, float countdownAll);
void DrawPanels(const int hp[3][2], const int winner[3], bool fighting);
void DrawTags();
bool DrawCover(float t, float in, float out);            // the loading screen before a round
void DrawResults(float x0, float y0, float x1, float y1, float t);

}  // namespace robin
