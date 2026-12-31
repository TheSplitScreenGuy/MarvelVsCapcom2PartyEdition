#include "robin.h"
#include <algorithm>

namespace robin {
namespace {
// Everybody once per round. Round 1 = the pairs of the character select.
constexpr int kTable[kRounds][kPairs][2] = {
    {{0, 1}, {2, 3}, {4, 5}}, {{0, 2}, {1, 4}, {3, 5}}, {{0, 3}, {1, 5}, {2, 4}}, {{0, 4}, {1, 3}, {2, 5}}, {{0, 5}, {1, 2}, {3, 4}}};
constexpr int kOrder[kRounds][kPairs] = {{0, 1, 2}, {0, 1, 2}, {2, 1, 0}, {2, 1, 0}, {1, 2, 0}};
State g_s;

void Rank(bool withFresh, Row* out) {
    int beat[kPlayers][kPlayers] = {}, time[kPlayers] = {};
    for (int p = 0; p < kPlayers; p++) { out[p] = Row{}; out[p].player = p; }
    for (const auto& round : g_s.fight)
        for (const Result& f : round) {
            if (f.winner == -2 || (f.fresh && !withFresh)) continue;
            for (int s = 0; s < 2; s++) time[f.p[s]] += f.steps;
            if (f.winner < 0) { out[f.p[0]].draws++; out[f.p[1]].draws++; continue; }
            const int w = f.p[f.winner], l = f.p[1 - f.winner];
            out[w].wins++; out[l].losses++; out[w].health += f.health; beat[w][l] = 1;
        }
    // Wins against the players level on points with this one only (three level players count between themselves).
    int among[kPlayers] = {};
    for (int a = 0; a < kPlayers; a++) for (int b = 0; b < kPlayers; b++) if (out[a].wins == out[b].wins) among[a] += beat[a][b];
    auto why = [&](const Row& a, const Row& b) {
        return a.wins != b.wins ? kByPoints : among[a.player] != among[b.player] ? kByHeadToHead : a.health != b.health ? kByHealth : kByTime;
    };
    std::stable_sort(out, out + kPlayers, [&](const Row& a, const Row& b) {
        if (a.wins != b.wins) return a.wins > b.wins;
        if (among[a.player] != among[b.player]) return among[a.player] > among[b.player];
        if (a.health != b.health) return a.health > b.health;
        return time[a.player] < time[b.player];
    });
    for (int i = 0; i < kPlayers; i++) { out[i].rank = i + 1; if (i + 1 < kPlayers) out[i].why = why(out[i], out[i + 1]); }
}
void RankBoth() { Rank(true, g_s.now); Rank(false, g_s.before); }
}  // namespace

void Start(bool oneByOne) {
    g_s = State{};
    g_s.oneByOne = oneByOne;
    for (int r = 0; r < kRounds; r++) for (int k = 0; k < kPairs; k++) for (int s = 0; s < 2; s++) g_s.fight[r][k].p[s] = kTable[r][k][s];
    g_s.next = Order(0, 0);
    RankBoth();
}
const State& Get() { return g_s; }
int Pair(int round, int pair, int side) { return kTable[round][pair][side & 1]; }
void NewCard() { for (auto& r : g_s.fight) for (Result& f : r) f.fresh = false; }
void Record(int round, int pair, int winner, int healthPercent, int steps) {
    if (round < 0 || round >= kRounds || pair < 0 || pair >= kPairs) return;
    Result& f = g_s.fight[round][pair];
    if (f.winner == -2) g_s.doneFights++;
    f.winner = winner < 0 ? -1 : winner & 1; f.health = winner < 0 ? 0 : healthPercent; f.steps = steps; f.fresh = true;
    RankBoth();
}
void SetNext(int round, int pair) { g_s.round = round; g_s.next = pair; }
int Order(int round, int i) { return kOrder[round < 0 ? 0 : round >= kRounds ? kRounds - 1 : round][i < 0 ? 0 : i > 2 ? 2 : i]; }
int FightNumber(int round, int pair) {
    for (int i = 0; i < kPairs; i++) if (Order(round, i) == pair) return round * kPairs + i + 1;
    return round * kPairs + 1;
}
int Champion() { return g_s.doneFights >= kRounds * kPairs ? g_s.now[0].player : -1; }

}  // namespace robin
