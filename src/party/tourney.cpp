#include "tourney.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "cursor.h"
#include "input.h"
#include "menuovl.h"
#include "robin.h"
#include "tourneyart.h"

namespace tourney {
using namespace art;
namespace {

struct Fight { int p[2] = {-1, -1}; int winner = -1; int hp = 0; int endedAt = 0; bool seen = false; };   // seen: its card has been up (One at a Time)
Fight g_f[7];              // 0..2 round 1, 3 semifinal, 4 final, 5 losers' semifinal, 6 losers' final
bool g_losers = false;
bool g_robin = false, g_oneByOne = false;
int g_at = 0;              // One at a Time: the cell being fought, or next
bool g_partial = false;    // the card is one between two fights of the same round (One at a Time)
bool g_first = false, g_repick = false;
int g_round = 0;           // round robin: 0..4
int g_cur[3] = {0, 1, 2};  // the fights on screen, by cell
int g_n = 0, g_stage = 0, g_heroes = 1;
int g_rank[3] = {-1, -1, -1};   // round 1's winning fights, most health first
bool g_next = false, g_again = false;
unsigned g_human = 0;
char g_title[24], g_coverTitle[24], g_sub[48], g_line[4][56];
uint32_t g_lineCol[4];
int g_lines = 0;
bool g_fresh[7] = {};      // fights that ended with the last RoundOver
bool g_moved = false;      // ... which led to a new stage
bool g_card = false;
DWORD g_cardAt = 0;
bool g_startHeld = true, g_skip = false;

int Won(const Fight& f) { return f.winner >= 0 ? f.p[f.winner] : -1; }
int Lost(const Fight& f) { return f.winner >= 0 ? f.p[1 - f.winner] : -1; }
void AddLine(uint32_t col, const char* fmt, int a = 0, int b = 0) {
    if (g_lines >= 4) return;
    _snprintf_s(g_line[g_lines], _TRUNCATE, fmt, a, b);
    g_lineCol[g_lines++] = col;
}
// The lower player number on the left, as on every other screen.
void SetPair(Fight& f, int a, int b) { f = Fight{}; f.p[0] = (std::min)(a, b); f.p[1] = (std::max)(a, b); }

void RobinTexts() {
    const robin::State& r = robin::Get();
    if (g_stage == 4) { const int p = robin::Champion(); strcpy_s(g_title, "CHAMPION"); AddLine(Col(p), "%dP WINS THE TOURNAMENT", p + 1); return; }
    _snprintf_s(g_title, _TRUNCATE, "ROUND %d", g_round + 1);
    strcpy_s(g_coverTitle, g_title);
    const int a = g_oneByOne ? r.next : 0;
    if (g_oneByOne) _snprintf_s(g_sub, _TRUNCATE, "FIGHT %d OF 15: %dP VS %dP", robin::FightNumber(g_round, a), g_f[a].p[0] + 1, g_f[a].p[1] + 1);
    else _snprintf_s(g_sub, _TRUNCATE, "%dP VS %dP - %dP VS %dP - %dP VS %dP", g_f[0].p[0] + 1, g_f[0].p[1] + 1, g_f[1].p[0] + 1, g_f[1].p[1] + 1, g_f[2].p[0] + 1, g_f[2].p[1] + 1);
}
void Texts() {
    g_lines = 0;
    if (g_robin) { RobinTexts(); return; }
    const Fight& c = g_f[g_cur[0]];
    if (g_stage == 4) {
        const int p = Won(g_f[4]);
        strcpy_s(g_title, "CHAMPION");
        AddLine(Col(p), "%dP WINS THE TOURNAMENT", p + 1);
        return;
    }
    const char* name = g_stage == 1 ? "ROUND 1" : g_stage == 2 ? "SEMIFINAL" : "FINAL";
    strcpy_s(g_title, g_again ? "DRAW" : name);
    strcpy_s(g_coverTitle, g_again ? "REMATCH" : name);
    if (g_n == 2 && g_stage > 1 && !g_again) strcpy_s(g_coverTitle, g_stage == 2 ? "SEMIFINALS" : "FINALS");
    if (g_n == 1) _snprintf_s(g_sub, _TRUNCATE, "%dP VS %dP", c.p[0] + 1, c.p[1] + 1);
    else if (g_n == 2 && !g_again) _snprintf_s(g_sub, _TRUNCATE, "%dP VS %dP  -  LOSERS: %dP VS %dP", c.p[0] + 1, c.p[1] + 1, g_f[g_cur[1]].p[0] + 1, g_f[g_cur[1]].p[1] + 1);
    else strcpy_s(g_sub, "THE DRAWN MATCHES AGAIN");
    if (g_again) {
        for (int k = 0; k < g_n; k++) AddLine(kWhite, "AGAIN: %dP VS %dP", g_f[g_cur[k]].p[0] + 1, g_f[g_cur[k]].p[1] + 1);
    } else if (g_stage == 2) {
        const Fight& best = g_f[g_rank[0]];
        for (int r = 0; r < 3; r++) AddLine(Col(Won(g_f[g_rank[r]])), "%dP WON WITH %d%% HEALTH", Won(g_f[g_rank[r]]) + 1, Percent(g_f[g_rank[r]].hp));
        AddLine(kWhite, "%dP WAITS IN THE FINAL", Won(best) + 1);
    } else if (g_stage == 3) {
        AddLine(kWhite, "%dP VS %dP", c.p[0] + 1, c.p[1] + 1);
    }
}

}  // namespace
int art::Percent(int hp) { const int full = 144 * g_heroes; return hp <= 0 ? 0 : (std::max)(1, (std::min)(100, hp * 100 / full)); }
uint32_t art::Col(int p) { return p >= 0 ? cursor::ColorArgbReal(p) | 0xFF000000 : kDim; }
bool art::Human(int p) { return p >= 0 && ((g_human >> p) & 1); }
int art::Heroes() { return g_heroes; }
// the portraits of everybody's heroes, and where the head is in each: the middle of the opaque pixels in the
// top fifth of the figure (rows are bottom-up).
namespace { bool g_has[18] = {}; float g_headU[18], g_headV[18]; }
bool art::Has(int s) { return s >= 0 && s < 18 && g_has[s]; }
float art::HeadU(int s) { return Has(s) ? g_headU[s] : 0.5f; }
float art::HeadV(int s) { return Has(s) ? g_headV[s] : 0.2f; }
void SetPortrait(int p, int hero, const uint32_t* rgba) {
    if (p < 0 || p > 5 || hero < 0 || hero > 2) return;
    const int s = p + 6 * hero;
    menuovl::SetImage(s, rgba);
    g_has[s] = rgba != nullptr;
    if (!rgba) return;
    int top = -1, bottom = 256;
    auto solid = [&](int y) { int n = 0; for (int x = 0; x < 256; x++) n += (rgba[y * 256 + x] >> 24) > 128; return n; };
    for (int y = 255; y >= 0 && top < 0; y--) if (solid(y) >= 4) top = y;
    for (int y = 0; y < 256 && bottom == 256; y++) if (solid(y) >= 4) bottom = y;
    if (top < 0) { g_headU[s] = 0.5f; g_headV[s] = 0.2f; return; }
    const int band = (std::max)(12, (top - bottom) / 5);
    double sum = 0, n = 0;
    for (int y = top; y > top - band && y >= 0; y--)
        for (int x = 0; x < 256; x++) if ((rgba[y * 256 + x] >> 24) > 128) { sum += x; n++; }
    g_headU[s] = n ? float(sum / n + 0.5) / 256.f : 0.5f;
    if (g_headU[s] > 0.60f) g_headU[s] = 0.44f;   // (Mega Man: a raised hand on the right is the highest part, the head is left of the middle)
    g_headV[s] = float(255 - top + band * 0.55f) / 256.f;
}

void Start(int heroes, bool losers, bool robin, bool oneByOne) {
    g_repick = false; g_robin = robin; g_oneByOne = oneByOne; g_partial = false; g_first = true; g_round = 0; g_at = 0;
    if (robin) robin::Start(oneByOne);
    g_losers = losers && !robin;
    for (int k = 0; k < 7; k++) g_f[k] = Fight{};
    for (int k = 0; k < 3; k++) { g_f[k].p[0] = 2 * k; g_f[k].p[1] = 2 * k + 1; g_cur[k] = k; g_rank[k] = -1; }
    g_n = 3; g_stage = 1; g_heroes = heroes < 1 ? 1 : heroes > 3 ? 3 : heroes;
    g_next = g_again = g_card = false;
    g_human = 0;
    input::PadInfo pads[24];
    const int n = input::Pads(pads, 24);
    for (int i = 0; i < n; i++) if (pads[i].player >= 0 && pads[i].player < 6) g_human |= 1u << pads[i].player;
    if (input::DirectorOn()) g_human = 0;   // all CPU: that controller only picks
    Texts();
}
void Stop() { g_stage = 0; g_n = 0; g_next = g_again = g_card = g_partial = g_robin = g_oneByOne = g_repick = false; }
bool On() { return g_stage != 0; }
void WantNext() { g_card = g_partial = false; g_next = g_stage >= 1 && g_stage <= 3; }
bool TakeNext() { const bool n = g_next; g_next = false; return n; }
int Stage() { return g_stage; }
int Cells() { return g_n; }
int Player(int cell, int side) {
    if (cell < 0 || cell >= g_n) return 2 * (cell < 0 ? 0 : cell) + (side & 1);
    return g_f[g_cur[cell]].p[side & 1];
}

// The order of a round's fights in One at a Time: the losers bracket's fight before the semifinal / final, else as they stand.
int FightAt(int i) { return g_robin ? robin::Order(g_round, i) : g_stage > 1 && g_n == 2 ? 1 - i : i; }
void NewCard() {
    g_card = true; g_cardAt = GetTickCount(); g_startHeld = true; g_skip = false;
}
void FightOver(int cell, int winner, int health, int steps) {
    if (g_stage < 1 || g_stage > 3 || cell < 0 || cell >= g_n) return;
    Fight& f = g_f[g_cur[cell]];
    for (bool& b : g_fresh) b = false;
    f.winner = winner; f.hp = winner < 0 ? 0 : health; f.endedAt = steps; f.seen = true;
    g_fresh[g_cur[cell]] = winner >= 0;
    g_partial = true; g_moved = false;
    for (int i = 0; i + 1 < g_n; i++) if (FightAt(i) == cell) { g_at = FightAt(i + 1); break; }
    if (g_robin) { robin::NewCard(); robin::Record(g_round, cell, winner, Percent(health), steps); robin::SetNext(g_round, g_at); }
    NewCard();
    Texts();
}
void CardDone() { g_card = g_partial = false; }
bool Robin() { return g_robin; }
bool OneAtATime() { return g_oneByOne; }
int CurrentCell() { return g_at; }
void SetRepick(bool on) { g_repick = on && g_robin; }
bool Repick() { return g_repick; }
bool TakeFirst() { const bool f = g_first; g_first = false; return f; }
int EndCell(int* artCell, int* artSide) {
    *artCell = -1; *artSide = 0;
    if (!g_robin) return 0;   // a knockout ends with the final, always cell 1
    const int c = robin::Champion();
    int any = 0;
    for (int k = 0; k < 3; k++) {
        const Fight& f = g_f[k];
        if (f.winner >= 0) any = k;
        for (int s = 0; s < 2; s++) if (f.p[s] == c) { if (f.winner == s) { *artCell = -1; return k; } *artCell = k; *artSide = s; }
    }
    return any;   // (the champion lost or drew the last fight: any other match, with the champion's portraits)
}
bool RobinRoundOver(const int* winner, const int* health, const int* steps, int cells) {
    robin::NewCard();
    for (int k = 0; k < cells && k < 3; k++) {
        Fight& f = g_f[k];
        if (f.seen) continue;
        f.winner = winner[k]; f.hp = winner[k] < 0 ? 0 : health[k]; f.endedAt = steps[k];
        robin::Record(g_round, k, winner[k], Percent(f.hp), steps[k]);
    }
    g_partial = false; g_again = false; g_moved = true;
    NewCard();
    if (g_round + 1 >= robin::kRounds) { g_stage = 4; robin::SetNext(robin::kRounds, 0); Texts(); return false; }
    g_round++;
    if (g_repick) g_first = true;   // (the new teams' portraits)
    for (int k = 0; k < 3; k++) SetPair(g_f[k], robin::Pair(g_round, k, 0), robin::Pair(g_round, k, 1));
    g_at = FightAt(0);
    robin::SetNext(g_round, g_at);
    Texts();
    return true;
}
bool RoundOver(const int* winner, const int* health, const int* endedAt, int cells) {
    if (g_stage < 1 || g_stage > 3) return false;
    if (g_robin) return RobinRoundOver(winner, health, endedAt, cells);
    g_partial = false;
    int again[3], na = 0;
    for (bool& b : g_fresh) b = false;
    for (int k = 0; k < cells && k < g_n; k++) {
        Fight& f = g_f[g_cur[k]];
        int won = winner[k];
        if (won < 0 && g_cur[k] >= 5) {   // a draw in the losers bracket holds nobody up: the one who lost round 1 more closely goes on
            auto closest = [](int p) { int r = 0; for (int j = 0; j < 3; j++) if (Lost(g_f[g_rank[j]]) == p) r = j; return r; };
            won = closest(f.p[1]) > closest(f.p[0]) ? 1 : 0;
        }
        if (won < 0) { again[na++] = g_cur[k]; continue; }
        f.winner = won; f.hp = winner[k] < 0 ? 0 : health[k]; f.endedAt = endedAt[k];
        g_fresh[g_cur[k]] = !f.seen;   // (One at a Time: the earlier ones had their card)
    }
    g_again = na > 0;
    g_moved = na == 0;
    NewCard();
    if (na) {
        for (int k = 0; k < na; k++) { g_cur[k] = again[k]; g_f[again[k]].seen = false; }
        g_n = na;
    } else if (g_stage == 1) {
        for (int k = 0; k < 3; k++) g_rank[k] = k;
        // Most health first; the same health: whoever won sooner waits.
        std::stable_sort(g_rank, g_rank + 3, [](int a, int b) {
            return g_f[a].hp != g_f[b].hp ? g_f[a].hp > g_f[b].hp : g_f[a].endedAt < g_f[b].endedAt;
        });
        SetPair(g_f[3], Won(g_f[g_rank[1]]), Won(g_f[g_rank[2]]));
        g_stage = 2; g_cur[0] = 3; g_n = 1;
        if (g_losers) { SetPair(g_f[5], Lost(g_f[g_rank[0]]), Lost(g_f[g_rank[1]])); g_cur[1] = 5; g_n = 2; }
    } else if (g_stage == 2) {
        SetPair(g_f[4], Won(g_f[g_rank[0]]), Won(g_f[3]));
        g_stage = 3; g_cur[0] = 4; g_n = 1;
        if (g_losers) { SetPair(g_f[6], Lost(g_f[g_rank[2]]), Won(g_f[5])); g_cur[1] = 6; g_n = 2; }
    } else {
        g_stage = 4;
    }
    g_at = FightAt(0);
    Texts();
    return g_stage != 4;
}
int LosersWinner() { return g_losers ? Won(g_f[6]) : -1; }
int Champion(int* side) {
    if (g_stage != 4) return -1;
    if (g_robin) { int ac, as; const int k = EndCell(&ac, &as); if (side) *side = g_f[k].winner == 1; return robin::Champion(); }
    if (side) *side = g_f[4].winner;
    return Won(g_f[4]);
}

const char* CardTitle() { return g_title; }
const char* CardLine(int i, uint32_t* argb) {
    if (i < 0 || i >= g_lines) return nullptr;
    *argb = g_lineCol[i];
    return g_line[i];
}
bool CardOn() { return g_card; }
float CardTime() { return float(GetTickCount() - g_cardAt) / 1000.f; }
float CardReady() { return g_robin ? robin::CardReady() : g_partial ? 2.6f : g_again ? 1.6f : g_stage == 2 ? 7.2f : 2.9f; }   // everybody has arrived: the countdown starts
constexpr float kCountdown = 30.f;   // (30 instead of 10 seconds, every tournament: TheSplitScreenGuy 2026-12-29)
bool CardOver() {
    if (g_stage == 4) return CardTime() >= (g_robin ? 13.5f : 11.f);   // (round robin: its result box stays 2.5 s longer)
    bool start = false;
    input::PadInfo pads[24];
    const int n = input::Pads(pads, 24);
    for (int i = 0; i < n; i++) start |= (pads[i].pad & 0x08) != 0;
    if (start && !g_startHeld && CardTime() >= CardReady()) g_skip = true;
    g_startHeld = start;
    return g_skip || CardTime() >= CardReady() + kCountdown;
}
uint32_t CardColor() { return g_stage == 4 ? Col(g_robin ? robin::Champion() : Won(g_f[4])) : 0xFFC9952F; }
const char* CoverTitle() { return g_coverTitle; }
const char* CoverSub() { return g_sub; }

// ---- Graphics --------------------------------------------------------------------------------------------
// The look "Comic Splash" (TheSplitScreenGuy 2026-12-29, after previews of two directions: "Yeah, I like A"): bold cards in the
// players' colours with black outlines and an arrow end that points at the next round, a ray burst behind the trophy,
// "K.O." stamps on the losers, slanted gold ribbons as headings. Everything is rects, quads, triangles, the round sprite,
// the two fonts and the players' portraits; no art of the game is in here.
namespace {
}  // namespace

// Two fights next to each other (the losers bracket's rounds): a panel under each one, the whole lower half.
void PairPanels(const int hp[3][2], const int winner[3], bool fighting) {
    menuovl::Rect(0, 540, kW, kH, 0xFF05040F);
    for (int k = 0; k < 2; k++) {
        const Fight& f = g_f[g_cur[k]];
        const bool lose = g_cur[k] >= 5;
        const float x0 = 12.f + k * 960.f, x1 = x0 + 936.f, y0 = 552, y1 = 1068, mid = (x0 + x1) / 2;
        Panel(x0, y0, x1, y1, g_stage == 2 ? (lose ? "LOSERS' SEMIFINAL" : "SEMIFINAL") : (lose ? "LOSERS' FINAL" : "FINAL"), lose ? kSteel : kGold);
        const int w = winner[k];
        char b[64];
        for (int s = 0; s < 2; s++) {
            const int p = f.p[s];
            const bool out = w >= 0 && w != s;
            const uint32_t col = Col(p);
            const float bx = s ? x1 - 24 - 290 : x0 + 24, by = y0 + 92;
            menuovl::Rect(bx - 5, by - 5, bx + 295, by + 285, kBlack);
            if (out) menuovl::RectV(bx, by, bx + 290, by + 200, 0xFF2B3158, 0xFF161A36);
            else {
                menuovl::RectV(bx, by, bx + 290, by + 200, Light(col, 0.15f), Dark(col, 0.40f));
                Q(bx + 170, by, bx + 230, by, bx + 110, by + 200, bx + 50, by + 200, 0x20FFFFFF);
                if (TeamSize(p) < 2) Face(p, bx + 9, by + 6, bx + 290, by + 200, 0x80000000, s == 1);
            }
            if (TeamSize(p) > 1) TeamFace(p, bx, by, bx + 290, by + 200, out, s == 1);
            else Face(p, bx + 1, by, bx + 289, by + 200, out ? 0xFF4E5684 : kWhite, s == 1);
            if (out) Ko(bx + 145, by + 110, 9);
            menuovl::Rect(bx, by + 200, bx + 290, by + 280, kNight);
            menuovl::Rect(bx, by + 198, bx + 290, by + 204, out ? 0xFF3A4064 : col);
            _snprintf_s(b, _TRUNCATE, "%dP", p + 1);
            const float tw = TxtW(b, 76) + (Human(p) ? 0.f : 86.f);
            Txt(bx + 145 - tw / 2, by + 206, b, 76, out ? Mix(col, 0xFF30365C, 0.45f) : Light(col, 0.25f), 0, !out);
            if (!Human(p)) Txt(bx + 145 + tw / 2, by + 226, "CPU", 38, kSoft, 2, false);
        }
        if (w >= 0) {
            _snprintf_s(b, _TRUNCATE, "%dP", f.p[w] + 1);
            menuovl::StyledText(mid - 6, y0 + 100, b, 12, kWhite, Col(f.p[w]), kBlack, Dark(Col(f.p[w]), 0.4f), 1);
            menuovl::StyledText(mid - 6, y0 + 204, "WINS", 9, kWhite, kGold, kBlack, kDepth, 1);
        } else {
            menuovl::StyledText(mid - 6, y0 + 124, "VS", 10, kWhite, kGold, kBlack, kDepth, 1);
            if (fighting) {
                Txt(mid, y0 + 222, "HEALTH", 32, kSoft, 1, false);
                Bar(x0 + 336, y0 + 268, mid - 8, y0 + 310, hp[k][0], true); Bar(mid + 8, y0 + 268, x1 - 336, y0 + 310, hp[k][1], false);
            }
        }
        menuovl::Rect(x0 + 16, y1 - 116, x1 - 16, y1 - 113, 0x40FFFFFF);
        if (g_stage == 2) {
            const char* wt = lose ? "WAITS IN THE LOSERS' FINAL" : "WAITS IN THE FINAL";
            const float tw = TxtW(wt, 50), xs = mid - (104 + 18 + tw) / 2;
            Chip(xs, y1 - 92, 104, 66, lose ? Lost(g_f[g_rank[2]]) : Won(g_f[g_rank[0]]));
            Txt(xs + 122, y1 - 88, wt, 50, kWhite, 0);
        } else {
            const char* wt = lose ? "THE WINNER TAKES THE LOSERS BRACKET" : "THE WINNER IS THE CHAMPION";
            const float size = lose ? 42.f : 50.f, tw = TxtW(wt, size), xs = mid - (lose ? tw : tw + 76) / 2;
            if (!lose) Trophy(xs + 26, y1 - 92, 0.29f);
            Txt(xs + (lose ? 0.f : 76.f), y1 - 84 - (size - 42) / 2, wt, size, kWhite, 0);
        }
    }
}
// Round 1: the two free bottom corners (480 x 540 each). Left the three fights, right who goes where.
void DrawPanels(const int hp[3][2], const int winner[3], bool fighting) {
    if (g_robin) { robin::DrawPanels(hp, winner, fighting); return; }
    if (g_stage > 1) { if (g_n == 2) PairPanels(hp, winner, fighting); return; }
    constexpr float kY0 = 552, kY1 = 1068, kCw = 100, kCh = 78;
    menuovl::Rect(0, 540, 480, kH, 0xFF05040F); menuovl::Rect(1440, 540, kW, kH, 0xFF05040F);
    float x0 = 12, x1 = 468;
    Panel(x0, kY0, x1, kY1, g_again ? "ROUND 1 - AGAIN" : "ROUND 1");
    char b[32];
    for (int i = 0; i < 3; i++) {
        const Fight& f = g_f[i];
        int cell = -1;
        for (int k = 0; k < g_n; k++) if (g_cur[k] == i) cell = k;
        const int w = f.winner >= 0 ? f.winner : cell >= 0 ? winner[cell] : -1;
        const float y = kY0 + 86 + i * 146.f, mid = (x0 + x1) / 2;
        if (i) menuovl::Rect(x0 + 16, y - 10, x1 - 16, y - 7, 0x40FFFFFF);
        for (int s = 0; s < 2; s++) {
            const float cx = s ? x1 - 18 - kCw : x0 + 18;
            const bool out = w >= 0 && w != s;
            Chip(cx, y, kCw, kCh, f.p[s], out);
            if (out) Ko(cx + kCw / 2, y + kCh + 22, 3.8f);
            else if (!Human(f.p[s])) Txt(cx + kCw / 2, y + kCh + 6, "CPU", 30, kSoft, 1, false);
        }
        if (w >= 0) {
            _snprintf_s(b, _TRUNCATE, "%dP WINS", f.p[w] + 1);
            menuovl::StyledText(mid - 4, y + 2, b, 4.2f, kWhite, Col(f.p[w]), kBlack, Dark(Col(f.p[w]), 0.4f), 1);
            _snprintf_s(b, _TRUNCATE, "%d%% health left", Percent(f.winner >= 0 ? f.hp : hp[cell][w]));
            Txt(mid, y + 50, b, 32, kWhite, 1);
        } else {
            Txt(mid, y - 6, "VS", 40, kWhite, 1);
            if (fighting && cell >= 0) { Bar(x0 + 144, y + 46, mid - 8, y + 74, hp[cell][0], true); Bar(mid + 8, y + 46, x1 - 144, y + 74, hp[cell][1], false); }
        }
    }
    x0 = 1452; x1 = 1908;
    Panel(x0, kY0, x1, kY1, "WHO GOES ON");
    // Winners so far, most health first.
    int won[3], n = 0;
    for (int i = 0; i < 3; i++) {
        int cell = -1;
        for (int k = 0; k < g_n; k++) if (g_cur[k] == i) cell = k;
        if (g_f[i].winner >= 0 || (cell >= 0 && winner[cell] >= 0)) won[n++] = i;
    }
    auto side = [&](int i) { if (g_f[i].winner >= 0) return g_f[i].winner; for (int k = 0; k < g_n; k++) if (g_cur[k] == i) return winner[k]; return -1; };
    auto left = [&](int i) { if (g_f[i].winner >= 0) return g_f[i].hp; for (int k = 0; k < g_n; k++) if (g_cur[k] == i) return hp[k][winner[k]]; return 0; };
    std::stable_sort(won, won + n, [&](int a, int c) { return left(a) > left(c); });
    const float y = kY0 + 86, cx = x1 - 18 - 112;
    Trophy(x0 + 46, y + 2, 0.25f);
    Txt(x0 + 90, y - 4, "FINAL", 52, kGold, 0);
    Txt(x0 + 22, y + 66, n == 3 ? "Most health left" : "Most health so far", 32, kSoft, 0, false);
    menuovl::Rect(x0 + 16, y + 136, x1 - 16, y + 139, 0x40FFFFFF);
    Txt(x0 + 22, y + 142, "SEMIFINAL", 52, kWhite, 0);
    Txt(x0 + 22, y + 212, "The other two winners", 32, kSoft, 0, false);
    for (int k = 0; k < 3; k++) {
        const float cy = k == 0 ? y : y + 146 + (k - 1) * 106.f;
        Chip(cx, cy, 112, 78, k < n ? g_f[won[k]].p[side(won[k])] : -1);
        if (k >= n) continue;
        _snprintf_s(b, _TRUNCATE, "%d%%", Percent(left(won[k])));
        if (k == 0) Txt(cx + 56, cy + 82, b, 38, kWhite, 1);
        else Txt(cx - 14, cy + 20, b, 38, kWhite, 2);
    }
    Txt((x0 + x1) / 2, kY1 - 52, n == 0 ? "Waiting for the first winner" : n == 1 ? "Two fights still going" : n == 2 ? "One fight still going" : "Round 1 is over", 34, kSoft, 1, false);
}

namespace {
const char* FightName(int fight) { return fight < 3 ? "ROUND 1" : fight == 3 ? "SEMIFINAL" : fight == 4 ? "FINAL" : fight == 5 ? "LOSERS' SEMIFINAL" : "LOSERS' FINAL"; }
// One at a Time: the cell whose fight is played now or next (-1 = every fight of the round at once), and its place in the round.
int OneCell() { return g_oneByOne && g_at >= 0 && g_at < g_n ? g_at : -1; }
int Turn(int cell) { for (int i = 0; i < g_n; i++) if (FightAt(i) == cell) return i; return 0; }
}  // namespace

void DrawTags() {
    if (g_robin) { robin::DrawTags(); return; }
    const int one = OneCell(), fight = g_cur[one >= 0 ? one : 0];   // (One at a Time: the fight on screen)
    char name[40];
    if (g_stage > 1) strcpy_s(name, FightName(fight));
    else if (one >= 0 && !g_again) _snprintf_s(name, _TRUNCATE, "ROUND 1: %d OF %d", Turn(one) + 1, g_n);
    else strcpy_s(name, "ROUND 1 REMATCH");
    TopTag(false, name);
    if (g_stage == 2 && fight >= 5) TopTag(true, "WAITING", Lost(g_f[g_rank[2]]));
    else if (g_stage == 2) TopTag(true, "WAITING", Won(g_f[g_rank[0]]));
}

// ---- The bracket between rounds ----------------------------------------------------------------------------
namespace {
Box R1Box(int i, int s) { return {60.f, 196.f + i * 262.f + s * 124.f, 350.f, 116.f}; }
Box SemiBox(int s) { return {600.f, (g_losers ? 226.f : 610.f) + s * 124.f, 350.f, 116.f}; }
Box FinalBox(int s) { return {1050.f, (g_losers ? 226.f : 330.f) + s * 124.f, 350.f, 116.f}; }
Box LoserBox(int round, int s) { return {round ? 1050.f : 600.f, 720.f + s * 124.f, 350.f, 116.f}; }
constexpr Box kChampBox{1490.f, 200.f, 380.f, 440.f};
bool Same(const Box& a, const Box& b) { return a.x == b.x && a.y == b.y; }
Box FightBox(int fight, int s) { return fight < 3 ? R1Box(fight, s) : fight == 3 ? SemiBox(s) : fight == 4 ? FinalBox(s) : LoserBox(fight - 5, s); }

void ChampIdle() {
    const Box& c = kChampBox;
    menuovl::Rect(c.x + 3, c.y + 4, c.x + c.w + 13, c.y + c.h + 14, 0xB0000000);
    menuovl::Rect(c.x - 6, c.y - 6, c.x + c.w + 6, c.y + c.h + 6, kBlack);
    menuovl::RectV(c.x, c.y, c.x + c.w, c.y + c.h, 0xFF1A2478, 0xFF0A0E36);
    Burst(c.x + c.w / 2, c.y + c.h / 2 - 10, 185, 16, 0x2CFFD040, 0.2f);
    Trophy(c.x + c.w / 2, c.y + 100, 1.12f);
}
void Versus(float cx, float y, int a, int b, float cw, float ch, float alpha) {
    if (alpha < 0.5f) return;
    Chip(cx - 46 - cw, y, cw, ch, a); Chip(cx + 46, y, cw, ch, b);
    Txt(cx, y + ch / 2 - 22, "VS", 40, kWhite, 1);
}
// "STARTS IN 28", ten lamps that go out one every three seconds, and how to skip it.
void Clock(float cx, float y, float wbar, int left, float a) {
    char num[8];
    _snprintf_s(num, _TRUNCATE, "%d", left);
    if (left > 0) {
        const float tw = TxtW("STARTS IN", 40), nw = menuovl::TextWidth(num, 9) + 18, xs = cx - (tw + 22 + nw) / 2;
        Txt(xs, y + 12, "STARTS IN", 40, Fade(kWhite, a), 0);
        if (a > 0.9f) menuovl::StyledText(xs + tw + 22, y, num, 9, kWhite, left > 3 ? kGold : 0xFFFF5040, kBlack, kDepth, 0);
    } else Txt(cx, y + 8, "Get ready!", 52, Fade(kGold, a), 1);
    const float seg = (wbar - 9 * 6) / 10;
    for (int k = 0; k < 10; k++) {
        const float x = cx - wbar / 2 + k * (seg + 6);
        menuovl::Rect(x, y + 78, x + seg, y + 92, Fade(k * 3 < left ? kGold : 0xFF2A2858, a));
    }
    Txt(cx, y + 102, "Start: begin now", 32, Fade(kSoft, a), 1, false);
}
// What comes next, once everybody has arrived: the right column with a losers bracket (it takes the middle), else under the final.
void Countdown(int left, float a) {
    char what[48];
    strcpy_s(what, g_again ? "DRAW! AGAIN" : g_losers ? (g_stage == 2 ? "NEXT: SEMIFINALS" : "NEXT: FINALS") : (g_stage == 2 ? "NEXT: SEMIFINAL" : "NEXT: FINAL"));
    // One at a Time: only the fight that comes first, by its name; and when the fight before it was a draw, a line that says so.
    const int one = OneCell();
    int drawn = -1;
    if (one >= 0 && !g_again) {
        if (g_stage == 1) _snprintf_s(what, _TRUNCATE, "NEXT: ROUND 1, FIGHT %d OF %d", Turn(one) + 1, g_n);
        else _snprintf_s(what, _TRUNCATE, "NEXT: %s", FightName(g_cur[one]));
        if (g_partial && Turn(one) > 0 && g_f[g_cur[FightAt(Turn(one) - 1)]].winner < 0) drawn = g_cur[FightAt(Turn(one) - 1)];
    }
    char again[64] = "";
    if (drawn >= 0) _snprintf_s(again, _TRUNCATE, "DRAW: %dP v %dP again after the round", g_f[drawn].p[0] + 1, g_f[drawn].p[1] + 1);
    const float x0 = g_losers ? 1466.f : 1040.f, y0 = g_losers ? 684.f : 730.f, x1 = g_losers ? 1894.f : 1880.f, y1 = g_losers ? 1020.f : 990.f, cx = (x0 + x1) / 2;
    Note(x0, y0, x1, y1, a);
    menuovl::RectV(x0, y0, x1, y0 + 62, Fade(0xFFFFE070, a), Fade(kGold, a));
    const float hs = (std::min)(44.f, 44.f * (x1 - x0 - 28) / (std::max)(1.f, TxtW(what, 44)));   // (a long name is set smaller)
    Txt(cx, y0 + 8 + (44 - hs) / 2, what, hs, Fade(kInk, a), 1, false);
    auto pl = [&](int k, int s) { return g_f[g_cur[k]].p[s]; };
    if (one >= 0) {
        const float fit = g_losers ? 400.f : 410.f, as = (std::min)(30.f, 30.f * fit / (std::max)(1.f, TxtW(again, 30)));
        if (g_losers) {
            Versus(cx, y0 + (drawn >= 0 ? 76.f : 100.f), pl(one, 0), pl(one, 1), 92, 58, a);
            if (drawn >= 0) Txt(cx, y0 + 152, again, as, Fade(kGold, a), 1);
            Clock(cx, y0 + 206, 388, left, a);
        } else {
            Versus(x0 + 210, y0 + (drawn >= 0 ? 78.f : 112.f), pl(one, 0), pl(one, 1), 120, 84, a);
            if (drawn >= 0) Txt(x0 + 210, y0 + 190, again, as, Fade(kGold, a), 1);
            Clock(x0 + 590, y0 + 96, 400, left, a);
        }
    } else if (g_losers) {
        if (g_n == 1) Versus(cx, y0 + 100, pl(0, 0), pl(0, 1), 92, 58, a);
        else if (g_n == 2) {
            Versus(cx, y0 + 78, pl(0, 0), pl(0, 1), 92, 58, a);
            if (g_cur[1] >= 5) Txt(x0 + 18, y0 + 156, "LOSERS", 30, Fade(kSoft, a), 0, false);
            Versus(cx + (g_cur[1] >= 5 ? 62.f : 0.f), y0 + 150, pl(1, 0), pl(1, 1), 74, 46, a);
        } else for (int k = 0; k < g_n; k++) Versus(cx, y0 + 72 + k * 44.f, pl(k, 0), pl(k, 1), 66, 36, a);
        Clock(cx, y0 + 206, 388, left, a);
    } else {
        if (g_n == 1) Versus(x0 + 210, y0 + 112, pl(0, 0), pl(0, 1), 120, 84, a);
        else for (int k = 0; k < g_n; k++) Versus(x0 + 210, y0 + 80 + k * 58.f, pl(k, 0), pl(k, 1), 84, 46, a);
        Clock(x0 + 590, y0 + 96, 400, left, a);
    }
}
// Who has the most health left and waits in the final.
void Waits(int p, float a) {
    const float x0 = g_losers ? 1466.f : 1100.f, x1 = g_losers ? 1894.f : 1820.f, y0 = 760, y1 = 900, cx = (x0 + x1) / 2;
    Note(x0, y0, x1, y1, a);
    Txt(cx, y0 + 12, "MOST HEALTH LEFT", 32, Fade(kGold, a), 1);
    const float tw = TxtW("WAITS IN THE FINAL", 40), xs = cx - (84 + 14 + tw) / 2;
    if (a > 0.5f) Chip(xs, y0 + 68, 84, 52, p);
    Txt(xs + 98, y0 + 70, "WAITS IN THE FINAL", 40, Fade(kWhite, a), 0);
}
}  // namespace

static void DrawCardScreen() {
    if (g_robin) { robin::DrawStandings(CardTime(), (std::max)(0.f, CardReady() + kCountdown - CardTime()), kCountdown); return; }
    const float t = CardTime();
    const bool toSemi = g_moved && g_stage == 2, toFinal = g_moved && g_stage == 3, toChamp = g_moved && g_stage == 4;
    // When each part happens: losers crossed off, then the winners go up.
    const float mSemi[2] = {toSemi ? Ease(t, 3.0f, 3.9f) : g_stage >= 2 ? 1.f : 0.f, toSemi ? Ease(t, 3.4f, 4.3f) : g_stage >= 2 ? 1.f : 0.f};
    const float mBest = toSemi ? Ease(t, 5.8f, 6.8f) : g_stage >= 2 ? 1.f : 0.f;
    const float mFinal = toFinal ? Ease(t, 1.7f, 2.7f) : g_stage >= 3 ? 1.f : 0.f;
    const float mChamp = toChamp ? Ease(t, 1.7f, 2.9f) : 0.f;
    auto cross = [&](int i) { return g_f[i].winner < 0 ? 0.f : !g_fresh[i] ? 1.f : Ease(t, 0.6f + (i < 3 ? i * 0.45f : 0), 1.2f + (i < 3 ? i * 0.45f : 0)); };
    const float noteA = toSemi || (g_again && g_stage == 1) ? Ease(t, 2.1f, 2.5f) : 1.f;
    const int champ = g_stage == 4 ? Won(g_f[4]) : -1;
    Backdrop(t, mChamp >= 1 ? Fade(Light(Col(champ), 0.5f), 0.16f) : 0u, kChampBox.x + kChampBox.w / 2, kChampBox.y + kChampBox.h / 2);
    Q(396, 24, 1576, 24, 1546, 124, 366, 124, 0xA0000000);
    Q(386, 14, 1566, 14, 1536, 110, 356, 110, kNight);
    Q(359, 102, 1539, 102, 1536, 110, 356, 110, kGold);
    menuovl::StyledText(960, 32, "KNOCKOUT TOURNAMENT", 8, kWhite, kGold, kEdge, kDepth, 1);
    Ribbon(225, 136, "ROUND 1");
    Ribbon(765, SemiBox(0).y - 62, "SEMIFINAL");
    Ribbon(1215, FinalBox(0).y - 62, "FINAL");
    Ribbon(kChampBox.x + kChampBox.w / 2, kChampBox.y - 66, "CHAMPION");
    if (g_losers) {
        menuovl::RectH(596, 652, 1404, 658, 0x00FFD040, 0xA0FFD040);
        Ribbon(765, 662, "LOSERS' SEMIFINAL", kSteel, kSteelInk, 32);
        Ribbon(1215, 662, "LOSERS' FINAL", kSteel, kSteelInk, 32);
        for (int k = 0; k < 4; k++) Empty(LoserBox(k / 2, k % 2));
    }
    for (int s = 0; s < 2; s++) { Empty(SemiBox(s)); Empty(FinalBox(s)); }

    // Everybody who moved on: from where to where, how far (u), and what their card shows once there.
    struct Move { Box a, b; int p; float u, midX, under; int pct; float out; bool champ; };
    Move mv[10];
    int n = 0;
    auto add = [&](const Box& a, const Box& b, int p, float u, float midX, float under = 0) { mv[n++] = Move{a, b, p, u, midX, under, -1, 0.f, false}; };
    auto mark = [&](const Box& b, int pct, float out) { for (int k = 0; k < n; k++) if (Same(mv[k].b, b)) { mv[k].pct = pct; mv[k].out = out; } };
    auto wonBox = [&](int p) { for (int i = 0; i < 3; i++) if (Won(g_f[i]) == p) return R1Box(i, g_f[i].winner); return R1Box(0, 0); };
    int best = -1;
    if (g_rank[0] >= 0 && g_stage >= 2) {
        best = Won(g_f[g_rank[0]]);
        const Fight& semi = g_f[3];
        for (int s = 0; s < 2; s++) add(wonBox(semi.p[s]), SemiBox(s), semi.p[s], mSemi[s], 500.f + s * 26.f);
        // (With a losers bracket the semifinal is level with the final: who waits goes under it into the lower slot.)
        const int wait = g_losers ? 1 : 0;
        add(wonBox(best), FinalBox(wait), best, mBest, 556.f, g_losers ? 492.f : 0.f);
        if (semi.winner >= 0) {
            mark(SemiBox(semi.winner), Percent(semi.hp), 0);
            mark(SemiBox(1 - semi.winner), -1, cross(3));
            add(SemiBox(semi.winner), FinalBox(1 - wait), Won(semi), mFinal, 990.f);
        }
        const Fight& fin = g_f[4];
        if (fin.winner >= 0) {
            const int w = Won(fin), slot = w == best ? wait : 1 - wait;
            mark(FinalBox(slot), Percent(fin.hp), 0);
            mark(FinalBox(1 - slot), -1, cross(4));
            add(FinalBox(slot), kChampBox, w, mChamp, 1448.f);
            mv[n - 1].champ = true;
        }
    }
    if (g_losers && g_rank[0] >= 0 && g_stage >= 2) {   // the losers bracket moves at the same time
        auto lostBox = [&](int p) { for (int i = 0; i < 3; i++) if (Lost(g_f[i]) == p) return R1Box(i, 1 - g_f[i].winner); return R1Box(0, 0); };
        const Fight &ls = g_f[5], &lf = g_f[6];
        const int waits = Lost(g_f[g_rank[2]]);
        for (int s = 0; s < 2; s++) add(lostBox(ls.p[s]), LoserBox(0, s), ls.p[s], mSemi[s], 450.f + s * 22.f);
        add(lostBox(waits), LoserBox(1, 1), waits, mBest, 584.f, 996.f);
        if (ls.winner >= 0) {
            mark(LoserBox(0, ls.winner), Percent(ls.hp), 0);
            mark(LoserBox(0, 1 - ls.winner), -1, cross(5));
            add(LoserBox(0, ls.winner), LoserBox(1, 0), Won(ls), mFinal, 990.f);
        }
        if (lf.winner >= 0) {
            const int slot = Won(lf) == waits ? 1 : 0;
            mark(LoserBox(1, slot), Percent(lf.hp), 0);
            mark(LoserBox(1, 1 - slot), -1, cross(6));
        }
    }
    // What comes next, once everybody has arrived.
    const float at = CardReady();
    const float a = g_stage < 4 ? Ease(t, at, at + 0.35f) : 0.f, pulse = 0.65f + 0.35f * std::sin((t - at) * 6.f);
    auto next = [&](const Box& b) {
        if (a > 0) for (int k = 0; k < g_n; k++) for (int s = 0; s < 2; s++) if ((OneCell() < 0 || k == OneCell()) && Same(b, FightBox(g_cur[k], s))) return a * pulse;
        return 0.f;
    };
    const float waitA = toSemi && t > 2.5f && mBest < 1 ? Ease(t, 2.5f, 2.8f) : 0.f;

    // Ways first, then the cards on them, then the cards on their way.
    for (int k = 0; k < n; k++) if (mv[k].u > 0) Path(mv[k].a, mv[k].b, mv[k].midX, mv[k].u, Col(mv[k].p), mv[k].under);
    if (mChamp >= 1) ChampWon(kChampBox, champ, t - 2.9f);
    else ChampIdle();
    for (int i = 0; i < 3; i++) {
        const Fight& f = g_f[i];
        for (int s = 0; s < 2; s++) {
            const bool won = f.winner == s;
            Card(R1Box(i, s), f.p[s], f.winner >= 0 && !won ? cross(i) : 0.f, won ? Percent(f.hp) : -1, noteA,
                 (std::max)(next(R1Box(i, s)), won && f.p[s] == best ? waitA : 0.f));
        }
    }
    for (int k = 0; k < n; k++) if (mv[k].u >= 1 && !mv[k].champ) Card(mv[k].b, mv[k].p, mv[k].out, mv[k].pct, 1, next(mv[k].b));
    for (int k = 0; k < n; k++) {
        const Move& m = mv[k];
        if (m.u <= 0 || m.u >= 1) continue;
        const float bx = m.champ ? m.b.x + (m.b.w - m.a.w) / 2 : m.b.x, by = m.champ ? m.b.y + (m.b.h - m.a.h) / 2 : m.b.y;
        const float x = m.a.x + (bx - m.a.x) * m.u, y = m.a.y + (by - m.a.y) * m.u - std::sin(m.u * kPi) * 40.f;
        for (int j = 0; j < 3; j++)   // speed lines behind it
            Q(x - 150 - j * 30, y + 22 + j * 34, x - 8, y + 22 + j * 34, x - 8, y + 34 + j * 34, x - 130 - j * 30, y + 34 + j * 34, Fade(Col(m.p), 0.55f));
        Card(Box{x, y, m.a.w, m.a.h}, m.p, 0, -1, 0);
    }
    if (waitA > 0) Waits(best, waitA);
    if (a > 0) Countdown((std::max)(0, int(std::ceil(at + kCountdown - t))), a);
    char b[48];
    if (g_losers && g_f[6].winner >= 0 && (!g_fresh[6] || t > 1.9f)) {
        const int lw = Won(g_f[6]);
        const float tw = TxtW("WINS THE LOSERS BRACKET", 40), xs = 1215 - (84 + 14 + tw) / 2;   // (plain text: a styled line this long costs 28000 vertices)
        Chip(xs, 1024, 84, 46, lw);
        Txt(xs + 98, 1024, "WINS THE LOSERS BRACKET", 40, kWhite, 0);
    }
    if (mChamp >= 1) {
        if (g_losers) {
            _snprintf_s(b, _TRUNCATE, "%dP WINS", champ + 1);
            menuovl::StyledText(1680, 690, b, 8, kWhite, Col(champ), kEdge, 0xFF14306A, 1);
            menuovl::StyledText(1680, 772, "IT ALL!", 8, kWhite, kGold, kEdge, 0xFF14306A, 1);
            Trophy(1680, 872, 0.62f);
            Star(1560, 940, 34, kGold); Star(1800, 940, 34, kGold);
        } else {
            _snprintf_s(b, _TRUNCATE, "%dP WINS IT ALL!", champ + 1);
            menuovl::StyledText(1440, 716, b, 9, kWhite, Col(champ), kEdge, 0xFF14306A, 1);
            Trophy(1440, 824, 0.8f);
            Star(1290, 910, 40, kGold); Star(1590, 910, 40, kGold);
        }
        Confetti(t - 2.9f);
    }
    Mask();
}

void DrawBracket() {
    DrawCardScreen();
    if (CardTime() < 0.4f) menuovl::Rect(-4000, -4000, 6000, 5000, Fade(kBlack, 1 - CardTime() / 0.4f));   // out of the dark, not a hard cut
}

// The results window: the champion with their portrait on the left, the bracket as chips and ways on the right.
void DrawResults(float X0, float Y0, float X1, float Y1, float t) {
    if (g_robin) { robin::DrawResults(X0, Y0, X1, Y1, t); return; }
    menuovl::RectV(X0, Y0, X1, Y1, 0xFF1C1F78, 0xFF0E1244);
    for (float x = X0 + 150; x + 120 < X1; x += 150) Q(x + 60, Y0, x + 120, Y0, x - 60, Y1, x - 120, Y1, 0x0AFFFFFF);
    menuovl::Frame(X0, Y0, X1, Y1, 3, 0x60FFFFFF);
    const int champ = Won(g_f[4]);
    if (champ < 0) return;
    const uint32_t col = Col(champ);
    char b[40];
    if (Human(champ)) _snprintf_s(b, _TRUNCATE, "%dP IS THE CHAMPION!", champ + 1);
    else _snprintf_s(b, _TRUNCATE, "CPU %dP IS THE CHAMPION!", champ + 1);
    const float slide = t < 0.35f ? 1.f - (t < 0 ? 0 : t) / 0.35f : 0.f, mid = (X0 + X1) / 2;
    if (slide < 0.02f) menuovl::StyledText(mid, Y0 + 24, b, 8, kWhite, col, kEdge, kDepth, 1);
    else menuovl::Text(mid - slide * 600, Y0 + 24, b, 8, Fade(col, 1 - slide), 1);
    // the champion on the left
    const float cx = X0 + 36, cy = Y0 + 120, cs = 340;
    menuovl::Rect(cx - 12, cy - 12, cx + cs + 12, cy + cs + 12, kBlack);
    menuovl::Rect(cx - 7, cy - 7, cx + cs + 7, cy + cs + 7, kGold);
    menuovl::RectV(cx, cy, cx + cs, cy + cs, Light(col, 0.30f), Dark(col, 0.50f));
    Burst(cx + cs / 2, cy + cs / 2, 168, 16, Fade(Light(col, 0.75f), 0.42f), 0.3f + t * 0.3f);
    Partners(champ, cx + 6, cy + 4, 328, false, kBoxLay2, kBoxLay3);
    const float in2 = TeamSize(champ) == 2 ? 12.f : 0.f;
    Whole(champ, cx + 14 + in2, cy + 12, 328, 0x90000000);
    Whole(champ, cx + 6 + in2, cy + 4, 328, kWhite);
    Trophy(cx + cs - 30, cy + cs - 96, 0.5f);
    if (t > 0.75f && LosersWinner() >= 0) {
        Txt(cx, cy + cs + 24, "LOSERS BRACKET", 34, kSteel, 0, false);
        Chip(cx + 4, cy + cs + 70, 88, 50, LosersWinner());
        Txt(cx + 108, cy + cs + 70, "won it", 40, kWhite, 0);
    }
    // the bracket on the right
    const float bx = X0 + 412, cw = 100, ch = 62, col3[3] = {bx + 125, bx + 450, bx + 790};
    const float ys[3] = {Y0 + 194, Y0 + 324, Y0 + 454}, sy = Y0 + 259, fy = Y0 + 384;
    const char* head[3] = {"ROUND 1", "SEMIFINAL", "FINAL"};
    int shown = 0;
    for (int c = 0; c < 3; c++) if (t >= 0.25f + c * 0.25f) { Ribbon(col3[c], Y0 + 120, head[c], kGold, kInk, 32); shown = c + 1; }
    const int waited = g_rank[0];
    if (shown >= 2 && waited >= 0)
        for (int i = 0; i < 3; i++) {   // round 1's winners to the semifinal
            if (i == waited || g_f[i].winner < 0) continue;
            const float x[4] = {col3[0] + 30 + cw + 6, bx + 296, bx + 296, col3[1] - 30 - cw - 6}, y[4] = {ys[i] + 31, ys[i] + 31, sy + 31, sy + 31};
            Way(x, y, 4, 1, Col(Won(g_f[i])));
        }
    if (shown >= 3 && waited >= 0) {   // who waited: under everything, straight to the final; the semifinal's winner joins them
        const float fl = col3[2] - 30 - cw * 1.15f - 6;
        const float x[6] = {col3[0] + 30 + cw + 6, bx + 270, bx + 270, bx + 626, bx + 626, fl}, y[6] = {ys[waited] + 31, ys[waited] + 31, Y0 + 562, Y0 + 562, fy + 54, fy + 54};
        Way(x, y, 6, 1, Col(Won(g_f[waited])));
        const float x2[4] = {col3[1] + 30 + cw + 6, bx + 600, bx + 600, fl}, y2[4] = {sy + 31, sy + 31, fy + 20, fy + 20};
        if (g_f[3].winner >= 0) Way(x2, y2, 4, 1, Col(Won(g_f[3])));
    }
    auto pair = [&](float pcx, float y, const Fight& f, float big) {
        const float w = cw * big, h = ch * big;
        for (int s = 0; s < 2; s++) {
            const float x = s ? pcx + 30 : pcx - 30 - w;
            Chip(x, y, w, h, f.p[s], f.winner >= 0 && f.winner != s);
            if (f.winner != s) continue;
            _snprintf_s(b, _TRUNCATE, "%d%% left", Percent(f.hp));
            Txt(x + w / 2, y + h + 4, b, 30, kWhite, 1);
        }
        Txt(pcx, y + h / 2 - 20, "VS", 34, kSoft, 1);
    };
    if (shown >= 1) for (int i = 0; i < 3; i++) pair(col3[0], ys[i], g_f[i], 1);
    if (shown >= 2) pair(col3[1], sy, g_f[3], 1);
    if (shown >= 3) pair(col3[2], fy, g_f[4], 1.15f);
    if (t > 0.75f && waited >= 0) {
        _snprintf_s(b, _TRUNCATE, "%dP waited in the final", Won(g_f[waited]) + 1);
        Txt(col3[2], fy + 132, b, 30, kSoft, 1, false);
    }
}

// ---- The loading screens between matches -------------------------------------------------------------------
namespace {
}  // namespace

// The REMATCH card of every mode (TheSplitScreenGuy 2026-12-29: "boost the visuals of the rematch art"): one family with the
// tournament's cards below, but one colour (the rematch's random hue) across the band, a turning "again" emblem instead of
// the VS badge, and no portraits, bracket or trophy. It can stay up as long as the loading takes: the emblem turns, the
// stripes drift, the arrows beside the line light up in turn.
void DrawRematchCard(const char* title, const char* sub, float hue, float t, float in, float out) {
    const uint32_t base = Hsv(hue, 0.72f, 0.62f), dark = Hsv(hue, 0.85f, 0.24f), light = Hsv(hue, 0.45f, 1.00f);
    const uint32_t deep = Hsv(hue, 0.80f, 0.12f), bright = Hsv(hue, 0.70f, 0.95f);
    const float away = Away(in, out), y0 = 300, y1 = 700;
    menuovl::RectV(0, 0, kW, kH, deep, dark);
    Bands(t, 0x0CFFFFFF);
    Burst(400, 500, 1900, 22, 0x10FFFFFF, t * 0.08f);
    Halftone(Fade(light, 0.22f), Fade(light, 0.22f));
    menuovl::Rect(0, y0 - 16, kW, y1 + 16, kBlack);
    menuovl::Rect(0, y0 - 9, kW, y0 - 3, kGold); menuovl::Rect(0, y1 + 3, kW, y1 + 9, kGold);
    menuovl::RectV(0, y0, kW, y1, bright, base);
    for (int k = 0; k < 16; k++) {   // stripes that drift along the band
        const float x = k * 150.f - 200 + std::fmod(t * 60.f, 150.f);
        Q(x + 100, y0, x + 170, y0, x + 70, y1, x, y1, 0x18FFFFFF);
    }
    for (int k = 0; k < 48; k += 2) {   // pixel blocks along both edges, as on the winner screen
        menuovl::Rect(k * 40.f, y0, k * 40.f + 40, y0 + 14, Fade(dark, 0.55f));
        menuovl::Rect(k * 40.f + 40, y1 - 14, k * 40.f + 80, y1, Fade(dark, 0.55f));
    }
    const float ex = 330 - away * 700, ey = 500;   // the emblem comes in from the left, the word from the right
    Diamond(ex, ey, 172, dark);
    Arrows(ex, ey, 80, 31, t * 1.6f, kWhite);
    const int len = int(strlen(title));
    menuovl::StyledText(1130 + away * 1500, y0 + 122, title, len <= 7 ? 21.f : 147.f / len, kWhite, light, kBlack, dark, 1);
    const float half = (std::max)(440.f, TxtW(sub, 54) / 2 + 60), by = 800 + away * 320;
    Note(960 - half, by, 960 + half, by + 96);
    Txt(960, by + 18, sub, 54, kWhite, 1);
    for (int k = 0; k < 3; k++)   // three arrows that light up one after the other
        for (int s = -1; s <= 1; s += 2) {
            const float x = 960 + s * (half + 70 + k * 46);
            menuovl::Tri(x - s * 14, by + 20, x + s * 14, by + 48, x - s * 14, by + 76, int(t * 3) % 3 == k ? kGold : Fade(kGold, 0.30f));
        }
    Mask();
}

// The tournament's SEMIFINALS / FINALS card: the next match as a "VS" splash, each half in its player's colour with their
// portrait; under it the losers bracket's match and who waits. False = not ours (a draw fought again: the REMATCH card).
bool DrawCover(float t, float in, float out) {
    if (g_robin) return robin::DrawCover(t, in, out);
    if (g_again || (g_stage != 2 && g_stage != 3) || g_n < 1) return false;
    // One at a Time: the fight that is played first is the large one (with a losers bracket that is the losers' fight).
    const bool final = g_stage == 3, lose = g_n == 2;
    const int first = lose && OneCell() >= 0 ? OneCell() : 0, other = lose ? 1 - first : 0;
    const Fight& f = g_f[g_cur[first]];
    const int pa = f.p[0], pb = f.p[1];
    const float away = Away(in, out), y0 = 262, y1 = 706, dl = -away * 1100, dr = away * 1100;
    Backdrop(t, 0, 962, 484);
    menuovl::Rect(0, 0, kW, kH, 0x70060418);
    // the two halves in the players' colours, a black slash between them
    menuovl::Rect(0, y0 - 16, kW, y1 + 16, kBlack);
    menuovl::Rect(0, y0 - 9, kW, y0 - 3, kGold); menuovl::Rect(0, y1 + 3, kW, y1 + 9, kGold);
    QV(dl - 200, y0, 1016 + dl, y0, 904 + dl, y1, dl - 200, y1, Light(Col(pa), 0.20f), Dark(Col(pa), 0.45f));
    QV(1016 + dr, y0, kW + 200 + dr, y0, kW + 200 + dr, y1, 904 + dr, y1, Light(Col(pb), 0.20f), Dark(Col(pb), 0.45f));
    for (int k = 0; k < 7; k++) {
        const float xl = k * 150.f + dl, xr = kW - k * 150.f + dr;
        Q(xl - 60, y0, xl + 10, y0, xl - 100, y1, xl - 170, y1, 0x16FFFFFF);
        Q(xr - 10, y0, xr + 60, y0, xr - 50, y1, xr - 120, y1, 0x16FFFFFF);
    }
    if (away < 0.5f) Q(1004, y0, 1040, y0, 928, y1, 892, y1, kBlack);
    const float side = y1 - y0 - 10;
    const float ia = CoverIn(pa), ib = CoverIn(pb);
    Partners(pa, 70 + ia + dl, y1 - side, side, false, kCoverLay2, kCoverLay3);
    Partners(pb, kW - 70 - side - ib + dr, y1 - side, side, true, kCoverLay2, kCoverLay3);
    Whole(pa, 84 + ia + dl, y1 - side, side, 0x90000000); Whole(pa, 70 + ia + dl, y1 - side, side, kWhite);
    Whole(pb, kW - 84 - side - ib + dr, y1 - side, side, 0x90000000, true); Whole(pb, kW - 70 - side - ib + dr, y1 - side, side, kWhite, true);
    char b[8];
    for (int s = 0; s < 2; s++) {
        const int p = s ? pb : pa;
        const float cx = (s ? 1250.f + dr : 650.f + dl);
        _snprintf_s(b, _TRUNCATE, "%dP", p + 1);
        menuovl::StyledText(cx, y0 + 130, b, 22, kWhite, Light(Col(p), 0.35f), kBlack, Dark(Col(p), 0.35f), 1);
        if (!Human(p)) { menuovl::Rect(cx - 50, y0 + 318, cx + 50, y0 + 366, kBlack); Txt(cx, y0 + 320, "CPU", 40, kWhite, 1, false); }
    }
    const float sc = 1 + away * 1.5f;   // the badge lands from large
    VsBadge(962, 484, 84, sc, 8.5f, away < 0.1f);
    // the word on its banner
    const float dy = -away * 320;
    Q(330, 44 + dy, 1630, 44 + dy, 1590, 226 + dy, 290, 226 + dy, 0xA0000000);
    Q(316, 30 + dy, 1616, 30 + dy, 1576, 208 + dy, 276, 208 + dy, kNight);
    Q(279, 196 + dy, 1579, 196 + dy, 1576, 208 + dy, 276, 208 + dy, kGold);
    menuovl::StyledText(946, 58 + dy, g_coverTitle, strlen(g_coverTitle) > 7 ? 15.f : 17.f, kWhite, kGold, kEdge, kDepth, 1);
    // the other match and who waits
    const float y = 790 + away * 400;
    if (lose) {
        const Fight& l = g_f[g_cur[other]];
        char name[40];
        _snprintf_s(name, _TRUNCATE, "%s%s", OneCell() >= 0 ? "THEN: " : "", FightName(g_cur[other]));
        Ribbon(420, y - 40, name, g_cur[other] >= 5 ? kSteel : kGold, g_cur[other] >= 5 ? kSteelInk : kInk, 36);
        if (OneCell() >= 0 && away < 0.1f) {   // which fight the large one is
            _snprintf_s(name, _TRUNCATE, "FIRST: %s", FightName(g_cur[first]));
            Ribbon(962, y0 - 6, name, g_cur[first] >= 5 ? kSteel : kGold, g_cur[first] >= 5 ? kSteelInk : kInk, 36);
        }
        Card(Box{70, y + 40, 350, 116}, l.p[0], 0, -1, 0);
        Card(Box{540, y + 40, 350, 116}, l.p[1], 0, -1, 0);
        menuovl::StyledText(442, y + 76, "VS", 5.5f, kWhite, kGold, kBlack, kDepth, 0);
    }
    const int lines = final ? 1 : lose ? 2 : 1;
    const float bw = lose || final ? 860.f : 640.f, x0 = lose ? 1010.f : 960.f - bw / 2, by = lines == 2 ? y + 30 : y + 62;
    Note(x0, by - 16, x0 + bw, by + lines * 74 + 4);
    if (final) {
        Trophy(x0 + 70, by + 2, 0.27f);
        Txt(x0 + 140, by + 6, "THE WINNER IS THE CHAMPION", 48, kWhite, 0);
    } else {
        Chip(x0 + 28, by + 4, 96, 56, Won(g_f[g_rank[0]]));
        Txt(x0 + 146, by + 4, "WAITS IN THE FINAL", 48, kWhite, 0);
        if (lose) {
            Chip(x0 + 28, by + 78, 96, 56, Lost(g_f[g_rank[2]]));
            Txt(x0 + 146, by + 78, "WAITS IN THE LOSERS' FINAL", 48, kWhite, 0);
        }
    }
    Mask();
    return true;
}

}  // namespace tourney
