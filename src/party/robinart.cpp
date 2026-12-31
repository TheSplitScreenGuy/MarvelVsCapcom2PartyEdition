// The round robin's screens (robin.h), in the tournaments' look "Comic Splash" (tourneyart.h). Design "League Table" (2026-12-29): a row
// per player, best first; every win is a block in the winner's colour that names who was beaten; on the right who beat whom, and
// what happened / what comes next. No art of the game is in here.
#include <windows.h>
#include <cstring>
#include "robin.h"
#include "tourneyart.h"

using namespace tourney::art;

namespace robin {
namespace {
constexpr uint32_t kSlotTop = 0xFF141A5C, kSlotBot = 0xFF0C1040, kPlayed = 0xFF8A6A10, kToCome = 0xFF2A2858, kSoftBlue = 0xFFA8B8FF;
constexpr float kRankX = 44, kCardX = 128, kSlotX = 510, kSlotW = 108, kSlotP = 118, kSlotH = 88, kPtsX = 1112, kRow0 = 200, kPitch = 138;
constexpr float kGX0 = 1250, kGX1 = 1890, kGC = (kGX0 + kGX1) / 2, kBY0 = 652, kBY1 = 1054;
constexpr int kFights = kRounds * kPairs;

float RowY(float r) { return kRow0 + r * kPitch; }
const Result& Nth(int n) { return Get().fight[n / kPairs][Get().oneByOne ? Order(n / kPairs, n % kPairs) : n % kPairs]; }   // the n-th fight, 0..14
int Winner(const Result& f) { return f.winner >= 0 ? f.p[f.winner] : -1; }
int Loser(const Result& f) { return f.winner >= 0 ? f.p[1 - f.winner] : -1; }
int NextFight() { return FightNumber(Get().round, Get().next) - 1; }   // One at a Time, 0..14

// When the card's parts happen (seconds): the k-th new block flies in, the rows change places, the results give way to what is next.
float FlyAt(int k) { return Get().oneByOne ? 0.2f : 0.4f + k * 0.35f; }
constexpr float kFly = 0.30f;
float SlideAt() { return Get().oneByOne ? 0.7f : 1.8f; }
float SlideEnd() { return Get().oneByOne ? 1.05f : 2.2f; }
float NextAt() { return Get().oneByOne ? 4.7f : 6.3f; }   // the result box stays until then (2.5 s longer: TheSplitScreenGuy 2026-12-29)
constexpr float kTieFor = 3.4f;
bool TopTied() { const State& s = Get(); return s.doneFights == kFights && s.now[0].wins == s.now[1].wins; }

struct Fresh { int n = 0; const Result* f[kPairs] = {}; float land[kPairs] = {}; };
Fresh TakeFresh() {
    Fresh r;
    for (int n = 0; n < kFights && r.n < kPairs; n++) if (Nth(n).fresh) { r.f[r.n] = &Nth(n); r.land[r.n] = FlyAt(r.n) + kFly; r.n++; }
    return r;
}
// Has the fight's result arrived on the screen by time t?
bool Landed(const Fresh& fr, const Result& f, float t) {
    if (f.winner == -2) return false;
    for (int k = 0; k < fr.n; k++) if (fr.f[k] == &f) return t >= fr.land[k];
    return true;
}
const Row& Find(const Row* rows, int p) { for (int i = 0; i < kPlayers; i++) if (rows[i].player == p) return rows[i]; return rows[0]; }

void Dim(float x, float y, float w, float h, int p) {   // the beaten player's chip, readable on a block
    menuovl::Rect(x - 4, y - 4, x + w + 4, y + h + 4, kBlack); menuovl::Rect(x, y, x + w, y + h, 0xFF2B3158);
    char b[8]; _snprintf_s(b, _TRUNCATE, "%dP", p + 1);
    const float s = h * 0.86f;
    Txt(x + w / 2, y + (h - s) / 2 - 1, b, s, Mix(Light(Col(p), 0.30f), 0xFF30365C, 0.12f), 1, false);
}
void Slot(float x, float y, float w, float h) {
    menuovl::Rect(x - 3, y - 3, x + w + 3, y + h + 3, 0x50A8B8FF); menuovl::RectV(x, y, x + w, y + h, kSlotTop, kSlotBot);
}
void Block(float x, float y, float w, float h, int p, int loser, bool fresh) {
    menuovl::Rect(x + 6, y + 7, x + w + 6, y + h + 7, 0xA0000000);
    if (fresh) menuovl::Rect(x - 10, y - 10, x + w + 10, y + h + 10, kGold);
    menuovl::Rect(x - 5, y - 5, x + w + 5, y + h + 5, kBlack);
    menuovl::RectV(x, y, x + w, y + h, Light(Col(p), 0.18f), Dark(Col(p), 0.60f));
    menuovl::Rect(x, y, x + w, y + 5, 0x50FFFFFF);
    const float ch = (std::min)(52.f, h - 16);
    Dim(x + 11, y + (h - ch) / 2 + 1, w - 22, ch, loser);
}
void Digits(float x, float y, int v, float px, uint32_t bot, uint32_t depth) {
    char b[8]; _snprintf_s(b, _TRUNCATE, "%d", v);
    menuovl::StyledText(x, y, b, px, kWhite, bot, kBlack, depth, 0);
}
void Head(const char* s) {
    Note(kGX0, kBY0, kGX1, kBY1);
    menuovl::RectV(kGX0, kBY0, kGX1, kBY0 + 62, 0xFFFFE070, kGold);
    Txt(kGC, kBY0 + 8, s, 44, kInk, 1, false);
}
void Vs(float cx, float y, int a, int b, float cw, float ch, float size) {
    Chip(cx - 50 - cw, y, cw, ch, a); Chip(cx + 50, y, cw, ch, b);
    Txt(cx, y + ch / 2 - size * 0.55f, "VS", size, kWhite, 1);
}
// "1P BEAT 4P" from x; returns its right end.
float Beat(float x, float y, int w, int l, float cw, float ch, float size) {
    Chip(x, y, cw, ch, w);
    const float tw = TxtW("BEAT", size);
    Txt(x + cw + 20, y + ch / 2 - size * 0.55f, "BEAT", size, kWhite, 0);
    Dim(x + cw + 40 + tw, y, cw, ch, l);
    return x + 2 * cw + 40 + tw;
}
void Timer(float cx, float y, float left, float all) {
    const int n = (std::max)(0, int(std::ceil(left))), total = int(all + 0.5f);
    if (n > 0) {
        char b[8]; _snprintf_s(b, _TRUNCATE, "%d", n);
        const float tw = TxtW("STARTS IN", 40), nw = menuovl::TextWidth(b, 9) + 18, xs = cx - (tw + 22 + nw) / 2;
        Txt(xs, y + 12, "STARTS IN", 40, kWhite, 0);
        menuovl::StyledText(xs + tw + 22, y, b, 9, kWhite, n > 3 ? kGold : 0xFFFF5040, kBlack, kDepth, 0);
    } else Txt(cx, y + 8, "Get ready!", 52, kGold, 1);
    const float seg = (560.f - (total - 1) * 6) / total;
    for (int k = 0; k < total; k++) { const float x = cx - 280 + k * (seg + 6); menuovl::Rect(x, y + 76, x + seg, y + 90, k < n ? kGold : kToCome); }
    Txt(cx, y + 98, "Start: begin now", 32, kSoft, 1, false);
}
void Pips(float cx, float y, float width, float h, float gap, float edge, int at) {   // the 15 fights: played, this one, to come
    const float seg = (width - (kFights - 1) * gap) / kFights;
    for (int k = 0; k < kFights; k++) {
        const float x = cx - width / 2 + k * (seg + gap);
        menuovl::Rect(x - edge, y - edge, x + seg + edge, y + h + edge, kBlack);
        menuovl::Rect(x, y, x + seg, y + h, k < at ? kPlayed : k == at ? kWhite : kToCome);
    }
}
void Ground(float t, float cx, float cy, uint32_t rays) {
    menuovl::RectV(0, 0, kW, kH, 0xFF24126E, 0xFF0C4C96);
    Bands(t, 0x0EFFFFFF);
    Burst(cx, cy, 2300, 22, rays ? rays : 0x12FFFFFF, t * 0.08f);
    for (int r = 0; r < 9; r++)
        for (int c = 0; c < 16 - r; c++) {
            const float rad = 13.f - r * 1.3f - c * 0.5f, x = kW - 22 - c * 34 - (r % 2) * 17;
            if (rad <= 1.5f) continue;
            Dot(x, kH - 20 - r * 30, rad, 0x3040D8FF); Dot(x, 20.f + r * 30, rad, 0x30FF60D0);
        }
}
void TieText(char (&b)[40], const Row& a, const Row& next) {
    if (a.why == kByHeadToHead) {
        bool met = false;   // (three level players: maybe not by their own fight)
        for (int n = 0; n < kFights; n++) met |= Winner(Nth(n)) == a.player && Loser(Nth(n)) == next.player;
        if (met) _snprintf_s(b, _TRUNCATE, "%dP BEAT %dP", a.player + 1, next.player + 1);
        else strcpy_s(b, "WINS AMONG THE TIED");
    } else strcpy_s(b, a.why == kByHealth ? "MORE HEALTH LEFT" : "FASTER FIGHTS");
}

void TableRow(const Fresh& fr, int p, float y, int rank, int moved, float t, bool hi) {
    const uint32_t col = Col(p);
    char b[24];
    Digits(kRankX, y + 23, rank, 10, rank == 1 ? kGold : kSoftBlue, kDepth);
    if (moved) {
        const float x = 8, ay = y + 44;
        if (moved > 0) { menuovl::Tri(x - 4, ay + 26, x + 13, ay - 4, x + 30, ay + 26, kBlack); menuovl::Tri(x + 2, ay + 22, x + 13, ay + 3, x + 24, ay + 22, 0xFF40E060); }
        else { menuovl::Tri(x - 4, ay, x + 30, ay, x + 13, ay + 30, kBlack); menuovl::Tri(x + 2, ay + 4, x + 24, ay + 4, x + 13, ay + 23, 0xFFFF5060); }
    }
    Card(Box{kCardX, y, 350, 116}, p, 0, -1, 0, hi ? 1.f : 0.f);
    int health = 0, wins = 0;
    for (int k = 0; k < kRounds; k++) Slot(kSlotX + k * kSlotP, y + 14, kSlotW, kSlotH);
    for (int n = 0; n < kFights; n++) {
        const Result& f = Nth(n);
        if (Winner(f) != p) continue;
        const float x = kSlotX + wins * kSlotP, cy = y + 14 + kSlotH / 2;
        float land = -1;
        for (int k = 0; k < fr.n; k++) if (fr.f[k] == &f) land = fr.land[k];
        if (land < 0 || t >= land) {
            if (land >= 0 && t < land + 0.6f) {   // a comic burst behind the block that has just landed
                const float s = 1.f + 0.25f * (1 - Ease(t, land, land + 0.2f));
                Burst(x + kSlotW / 2, cy, 84 * s, 12, kBlack, 0.13f, 0.62f); Burst(x + kSlotW / 2, cy, 77 * s, 12, kGold, 0.13f, 0.5f);
            }
            Block(x, y + 14, kSlotW, kSlotH, p, Loser(f), land >= 0);
            health += f.health; wins++;
        } else if (t > land - kFly) {   // on its way, from the right along its own row
            const float u = (t - land + kFly) / kFly, fx = x + (1 - u * u) * 430;
            for (int j = 0; j < 3; j++) menuovl::Rect(fx + kSlotW + 10, y + 30 + j * 26, fx + kSlotW + 150 - j * 30, y + 38 + j * 26, Fade(col, 0.7f));
            Block(fx, y + 14, kSlotW, kSlotH, p, Loser(f), true);
        }
    }
    _snprintf_s(b, _TRUNCATE, "HEALTH %d", health);
    Txt(kCardX + 178, y + 76, b, 30, kWhite, 0);
    Digits(kPtsX, y + 23, wins, 10, Light(col, 0.2f), Dark(col, 0.45f));
}
void TieBracket(int r) {
    const float a = RowY(float(r)), b = RowY(float(r + 1)), x = 1204;
    menuovl::Rect(x - 14, a + 54, x + 8, a + 64, kBlack); menuovl::Rect(x - 14, b + 54, x + 8, b + 64, kBlack); menuovl::Rect(x - 2, a + 54, x + 8, b + 64, kBlack);
    menuovl::Rect(x - 12, a + 56, x + 6, a + 62, kGold); menuovl::Rect(x - 12, b + 56, x + 6, b + 62, kGold); menuovl::Rect(x, a + 56, x + 6, b + 62, kGold);
}
void Grid(const Fresh& fr, float t, int fa, int fb) {   // fa beat fb: also framed (what decided first place)
    Ribbon(kGC, 136, "WHO BEAT WHOM");
    constexpr float cw = 82, ch = 50, px = kGX0 + 98, py = 258;
    const Result* res[kPlayers][kPlayers] = {};
    for (int n = 0; n < kFights; n++) { const Result& f = Nth(n); if (Landed(fr, f, t)) res[f.p[0]][f.p[1]] = res[f.p[1]][f.p[0]] = &f; }
    for (int j = 0; j < kPlayers; j++) Chip(px + j * 90, 200, cw, 44, j);
    for (int i = 0; i < kPlayers; i++) {
        const float y = py + i * 58;
        Chip(kGX0 + 2, y, 82, ch, i);
        for (int j = 0; j < kPlayers; j++) {
            const float x = px + j * 90;
            const Result* f = res[i][j];
            menuovl::Rect(x - 3, y - 3, x + cw + 3, y + ch + 3, kBlack);
            if (i == j) { menuovl::Rect(x, y, x + cw, y + ch, kNight); Q(x + 8, y + ch - 6, x + cw - 14, y + 4, x + cw - 8, y + 6, x + 14, y + ch - 4, kToCome); }
            else if (!f) { menuovl::RectV(x, y, x + cw, y + ch, kSlotTop, kSlotBot); Dot(x + cw / 2, y + ch / 2, 5, 0x50A8B8FF); }
            else if (Winner(*f) == i) {
                if (f->fresh || (i == fa && j == fb)) { menuovl::Rect(x - 7, y - 7, x + cw + 7, y + ch + 7, kGold); menuovl::Rect(x - 2, y - 2, x + cw + 2, y + ch + 2, kBlack); }
                menuovl::RectV(x, y, x + cw, y + ch, Light(Col(i), 0.18f), Dark(Col(i), 0.60f));
                Txt(x + cw / 2, y - 1, "W", 46, kWhite, 1);
            } else { menuovl::Rect(x, y, x + cw, y + ch, 0xFF2B3158); Txt(x + cw / 2, y - 1, f->winner < 0 ? "D" : "L", 46, 0xFF8E98C8, 1, false); }
        }
    }
    bool draw = false;
    for (int n = 0; n < kFights; n++) draw |= Nth(n).winner == -1;
    Txt(kGC, 608, draw ? "Read across:  W = won,  L = lost,  D = draw" : "Read across:  W = won,  L = lost", 28, kSoft, 1, false);
}
void ResultsBox(const Fresh& fr, float t) {
    const State& s = Get();
    char b[48];
    if (!s.oneByOne) {
        _snprintf_s(b, _TRUNCATE, "ROUND %d RESULTS", s.doneFights / kPairs); Head(b);
        for (int k = 0; k < fr.n; k++) {
            if (t < fr.land[k] - kFly) continue;
            const Result& f = *fr.f[k];
            const float y = kBY0 + 86 + k * 104;
            if (f.winner < 0) {
                Dim(kGX0 + 28, y, 116, 68, f.p[0]); Txt(kGX0 + 164, y + 12, "DREW", 40, kWhite, 0); Dim(kGX0 + 184 + TxtW("DREW", 40), y, 116, 68, f.p[1]);
                Txt(kGX1 - 28, y + 14, "no point", 36, kSoft, 2, false);
                continue;
            }
            Beat(kGX0 + 28, y, Winner(f), Loser(f), 116, 68, 40);
            _snprintf_s(b, _TRUNCATE, "%d%%", f.health);
            Txt(kGX1 - 28, y - 6, b, 50, kWhite, 2); Txt(kGX1 - 28, y + 44, "health left", 28, kSoft, 2, false);
        }
        return;
    }
    _snprintf_s(b, _TRUNCATE, "FIGHT %d RESULT", s.doneFights); Head(b);
    if (!fr.n) return;
    const Result& f = *fr.f[0];
    if (f.winner < 0) { Vs(kGC, kBY0 + 96, f.p[0], f.p[1], 160, 96, 52); menuovl::StyledText(kGC, kBY0 + 262, "DRAW - NO POINT", 6, kWhite, kGold, kBlack, kDepth, 1); return; }
    const int w = Winner(f);
    Beat(kGC - (360 + TxtW("BEAT", 56)) / 2, kBY0 + 96, w, Loser(f), 160, 96, 56);
    _snprintf_s(b, _TRUNCATE, "%d%% health left", f.health); Txt(kGC, kBY0 + 214, b, 44, kWhite, 1);
    _snprintf_s(b, _TRUNCATE, "1 POINT FOR %dP", w + 1); menuovl::StyledText(kGC, kBY0 + 296, b, 6, kWhite, Col(w), kBlack, Dark(Col(w), 0.4f), 1);
}
void NextBox(float left, float all) {
    const State& s = Get();
    char b[48];
    if (s.round >= kRounds) return;
    if (!s.oneByOne) {
        _snprintf_s(b, _TRUNCATE, "NEXT: ROUND %d OF 5", s.round + 1); Head(b);
        for (int k = 0; k < kPairs; k++) Vs(kGC, kBY0 + 80 + k * 62, Pair(s.round, k, 0), Pair(s.round, k, 1), 150, 46, 40);
        Timer(kGC, kBY0 + 268, left, all);
        return;
    }
    const int n = NextFight();
    _snprintf_s(b, _TRUNCATE, "NEXT: FIGHT %d OF 15", n + 1); Head(b);
    Vs(kGC, kBY0 + 82, Nth(n).p[0], Nth(n).p[1], 190, 84, 52);
    if (n + 1 < kFights) {
        const Result& f = Nth(n + 1);
        const float tw = TxtW("THEN", 32), x = kGC - (tw + 258) / 2, y = kBY0 + 188;
        Txt(x, y, "THEN", 32, kSoft, 0, false);
        Chip(x + tw + 20, y, 84, 40, f.p[0]); Txt(x + tw + 139, y, "VS", 30, kSoft, 1, false); Chip(x + tw + 174, y, 84, 40, f.p[1]);
    }
    Pips(kGC, kBY0 + 246, 560, 14, 6, 2, n);
    Timer(kGC, kBY0 + 274, left, all);
}
void TieBox() {   // the last fight is over and first place is level on points
    const State& s = Get();
    const Row &a = s.now[0], &c = s.now[1];
    char b[48];
    Head("TIE AT THE TOP");
    _snprintf_s(b, _TRUNCATE, "%d POINTS EACH", a.wins);
    float x = kGC - (268 + TxtW(b, 44)) / 2;
    Chip(x, kBY0 + 84, 110, 60, a.player); Chip(x + 134, kBY0 + 84, 110, 60, c.player); Txt(x + 268, kBY0 + 88, b, 44, kWhite, 0);
    int met = -1;
    for (int n = 0; n < kFights; n++) if (Winner(Nth(n)) == a.player && Loser(Nth(n)) == c.player) met = n;
    if (a.why == kByHeadToHead && met >= 0) {
        Txt(kGC, kBY0 + 164, "Their own fight decides:", 34, kSoft, 1, false);
        if (s.oneByOne) _snprintf_s(b, _TRUNCATE, "IN FIGHT %d", met + 1); else _snprintf_s(b, _TRUNCATE, "IN ROUND %d", met / kPairs + 1);
        x = kGC - (284 + TxtW("BEAT", 44) + TxtW(b, 44)) / 2;
        Txt(Beat(x, kBY0 + 214, a.player, c.player, 110, 60, 44) + 24, kBY0 + 218, b, 44, kWhite, 0);
    } else if (a.why == kByHeadToHead) {
        Txt(kGC, kBY0 + 164, "The fights between the tied players decide:", 32, kSoft, 1, false);
        _snprintf_s(b, _TRUNCATE, "%dP WON THE MOST OF THEM", a.player + 1); Txt(kGC, kBY0 + 218, b, 42, kWhite, 1);
    } else {
        Txt(kGC, kBY0 + 164, "All fights together decide:", 34, kSoft, 1, false);
        if (a.why == kByHealth) _snprintf_s(b, _TRUNCATE, "MORE HEALTH LEFT: %d to %d", a.health, c.health); else strcpy_s(b, "FASTER FIGHTS");
        Txt(kGC, kBY0 + 218, b, 44, kWhite, 1);
    }
    _snprintf_s(b, _TRUNCATE, "%dP TAKES FIRST", a.player + 1);
    menuovl::StyledText(kGC, kBY0 + 312, b, 6, kWhite, Col(a.player), kBlack, Dark(Col(a.player), 0.4f), 1);
}
void Banner(const char* s, float px, float dy) {
    Q(330, 38 + dy, 1630, 38 + dy, 1590, 196 + dy, 290, 196 + dy, 0xA0000000);
    Q(316, 24 + dy, 1616, 24 + dy, 1576, 178 + dy, 276, 178 + dy, kNight); Q(279, 166 + dy, 1579, 166 + dy, 1576, 178 + dy, 276, 178 + dy, kGold);
    menuovl::StyledText(946, 24 + (142 - px * 7) / 2 + dy, s, px, kWhite, kGold, kEdge, kDepth, 1);
}
// One fight of the round, where it will be played: two halves in the players' colours with their portraits.
void FightPanel(float x0, float y0, float x1, float y1, int a, int c, float scale) {
    const float h = y1 - y0, mid = (x0 + x1) / 2, sl = h * 0.125f, ph = h - 8, cy = y0 + h / 2;
    menuovl::Rect(x0 + 8, y0 + 10, x1 + 20, y1 + 22, 0xA0000000);
    menuovl::Rect(x0 - 12, y0 - 12, x1 + 12, y1 + 12, kBlack); menuovl::Rect(x0 - 7, y0 - 7, x1 + 7, y1 + 7, kGold); menuovl::Rect(x0 - 2, y0 - 2, x1 + 2, y1 + 2, kBlack);
    QV(x0, y0, mid + sl, y0, mid - sl, y1, x0, y1, Light(Col(a), 0.20f), Dark(Col(a), 0.45f));
    QV(mid + sl, y0, x1, y0, x1, y1, mid - sl, y1, Light(Col(c), 0.20f), Dark(Col(c), 0.45f));
    for (int k = 0; k < 3; k++) {
        Q(x0 + k * 130 + 90, y0, x0 + k * 130 + 150, y0, x0 + k * 130 + 150 - 2 * sl, y1, x0 + k * 130 + 90 - 2 * sl, y1, 0x16FFFFFF);
        Q(x1 - k * 130 - 100, y0, x1 - k * 130 - 40, y0, x1 - k * 130 - 40 - 2 * sl, y1, x1 - k * 130 - 100 - 2 * sl, y1, 0x16FFFFFF);
    }
    Q(mid + sl - 9, y0, mid + sl + 9, y0, mid - sl + 9, y1, mid - sl - 9, y1, kBlack);
    const float ia = PanelIn(a, ph), ic = PanelIn(c, ph);
    Partners(a, x0 + ia, y1 - ph, ph, false, kPanelLay2, kPanelLay3);
    Partners(c, x1 - ph - ic, y1 - ph, ph, true, kPanelLay2, kPanelLay3);
    Whole(a, x0 + ia + 10, y1 - ph, ph, 0x90000000); Whole(a, x0 + ia, y1 - ph, ph, kWhite);
    Whole(c, x1 - ph - ic - 10, y1 - ph, ph, 0x90000000, true); Whole(c, x1 - ph - ic, y1 - ph, ph, kWhite, true);
    char b[8];
    for (int s = 0; s < 2; s++) {
        const int p = s ? c : a;
        const float cx = s ? mid + 150 : mid - 150;
        _snprintf_s(b, _TRUNCATE, "%dP", p + 1);
        menuovl::StyledText(cx - 8, cy - 46, b, 12, kWhite, Light(Col(p), 0.35f), kBlack, Dark(Col(p), 0.35f), 1);
        if (!Human(p)) { menuovl::Rect(cx - 44, cy + 58, cx + 44, cy + 98, kBlack); Txt(cx, cy + 59, "CPU", 34, kWhite, 1, false); }
    }
    VsBadge(mid, cy, 48, scale, 5, scale < 1.15f);
}
void RoundCover(float t, float in, float out) {
    const State& s = Get();
    char b[32];
    Ground(t, 960, 540, 0);
    menuovl::Rect(0, 0, kW, kH, 0x70060418);
    const float away = Away(in, out);
    float a[3]; for (int k = 0; k < 3; k++) a[k] = Away((std::max)(0.f, (std::min)(1.f, in * 1.5f - k * 0.25f)), out);
    _snprintf_s(b, _TRUNCATE, "ROUND %d", s.round + 1); Banner(b, 15, -away * 320);
    const float sc = 1 + away;
    FightPanel(24 - a[0] * 1000, 236, 944 - a[0] * 1000, 556, Pair(s.round, 0, 0), Pair(s.round, 0, 1), sc);
    FightPanel(976 + a[1] * 1000, 236, 1896 + a[1] * 1000, 556, Pair(s.round, 1, 0), Pair(s.round, 1, 1), sc);
    const float d = away * 600, d2 = a[2] * 600;
    Note(40, 690 + d, 440, 880 + d);
    _snprintf_s(b, _TRUNCATE, "ROUND %d OF 5", s.round + 1); Txt(240, 702 + d, b, 44, kWhite, 1);
    for (int k = 0; k < kRounds; k++) {
        const float x = 70.f + k * 70;
        menuovl::Rect(x - 4, 776 + d, x + 64, 844 + d, kBlack);
        menuovl::RectV(x, 780 + d, x + 60, 840 + d, k < s.round ? kPlayed : k == s.round ? 0xFFFFE070 : kToCome, k < s.round ? 0xFF5A4408 : k == s.round ? kGold : 0xFF1A1840);
        _snprintf_s(b, _TRUNCATE, "%d", k + 1); Txt(x + 30, 782 + d, b, 46, k > s.round ? kSoft : kInk, 1, false);
    }
    Note(1480, 690 + d, 1880, 880 + d);
    Txt(1680, 702 + d, "EVERYONE FIGHTS", 40, kWhite, 1); Txt(1680, 752 + d, "EVERYONE", 40, kWhite, 1); Txt(1680, 818 + d, "1 point per win", 36, kGold, 1);
    FightPanel(500, 616 + d2, 1420, 936 + d2, Pair(s.round, 2, 0), Pair(s.round, 2, 1), sc);
    Txt(960, 978 + d, "Your fight plays where your card is", 40, kWhite, 1);
}
void FightCover(float t, float in, float out) {
    const int n = NextFight();
    const Result& f = Nth(n);
    const int pa = f.p[0], pb = f.p[1];
    const float away = Away(in, out), y0 = 262, y1 = 706, dl = -away * 1100, dr = away * 1100, side = y1 - y0 - 10;
    char b[40];
    Ground(t, 960, 484, 0);
    menuovl::Rect(0, 0, kW, kH, 0x70060418);
    menuovl::Rect(0, y0 - 16, kW, y1 + 16, kBlack); menuovl::Rect(0, y0 - 9, kW, y0 - 3, kGold); menuovl::Rect(0, y1 + 3, kW, y1 + 9, kGold);
    QV(dl - 200, y0, 1016 + dl, y0, 904 + dl, y1, dl - 200, y1, Light(Col(pa), 0.20f), Dark(Col(pa), 0.45f));
    QV(1016 + dr, y0, kW + 200 + dr, y0, kW + 200 + dr, y1, 904 + dr, y1, Light(Col(pb), 0.20f), Dark(Col(pb), 0.45f));
    for (int k = 0; k < 7; k++) {
        const float xl = k * 150.f + dl, xr = kW - k * 150.f + dr;
        Q(xl - 60, y0, xl + 10, y0, xl - 100, y1, xl - 170, y1, 0x16FFFFFF); Q(xr - 10, y0, xr + 60, y0, xr - 50, y1, xr - 120, y1, 0x16FFFFFF);
    }
    if (away < 0.5f) Q(1004, y0, 1040, y0, 928, y1, 892, y1, kBlack);
    const float ia = CoverIn(pa), ib = CoverIn(pb);
    Partners(pa, 70 + ia + dl, y1 - side, side, false, kCoverLay2, kCoverLay3);
    Partners(pb, kW - 70 - side - ib + dr, y1 - side, side, true, kCoverLay2, kCoverLay3);
    Whole(pa, 84 + ia + dl, y1 - side, side, 0x90000000); Whole(pa, 70 + ia + dl, y1 - side, side, kWhite);
    Whole(pb, kW - 84 - side - ib + dr, y1 - side, side, 0x90000000, true); Whole(pb, kW - 70 - side - ib + dr, y1 - side, side, kWhite, true);
    for (int s = 0; s < 2; s++) {
        const int p = s ? pb : pa;
        const float cx = s ? 1250.f + dr : 650.f + dl;
        _snprintf_s(b, _TRUNCATE, "%dP", p + 1);
        menuovl::StyledText(cx, y0 + 130, b, 22, kWhite, Light(Col(p), 0.35f), kBlack, Dark(Col(p), 0.35f), 1);
        if (!Human(p)) { menuovl::Rect(cx - 50, y0 + 318, cx + 50, y0 + 366, kBlack); Txt(cx, y0 + 320, "CPU", 40, kWhite, 1, false); }
    }
    VsBadge(962, 484, 84, 1 + away * 1.5f, 8.5f, away < 0.1f);
    _snprintf_s(b, _TRUNCATE, "FIGHT %d OF 15", n + 1); Banner(b, 14, -away * 320);
    static const char* const kPlace[6] = {"1ST", "2ND", "3RD", "4TH", "5TH", "6TH"};
    const float d = away * 400;
    for (int s = 0; s < 2; s++) {
        const Row& r = Find(Get().now, s ? pb : pa);
        const float x0 = s ? 1380.f : 60.f;
        Note(x0, 776 + d, x0 + 480, 900 + d);
        Chip(x0 + 22, 800 + d, 120, 76, r.player);
        Txt(x0 + 166, 786 + d, kPlace[(r.rank - 1) % 6], 52, kGold, 0);
        _snprintf_s(b, _TRUNCATE, r.wins == 1 ? "%d win so far" : "%d wins so far", r.wins); Txt(x0 + 166, 846 + d, b, 36, kWhite, 0);
    }
    if (n + 1 < kFights) { Note(640, 776 + d, 1280, 900 + d); Txt(960, 782 + d, "THEN", 34, kSoft, 1, false); Vs(960, 828 + d, Nth(n + 1).p[0], Nth(n + 1).p[1], 150, 56, 40); }
    Pips(960, 958 + d, 1200, 24, 8, 3, n);
    _snprintf_s(b, _TRUNCATE, "%d of 15 fights played  -  1 point per win", n); Txt(960, 1000 + d, b, 34, kSoft, 1, false);
}
}  // namespace

float CardReady() { return NextAt(); }

void DrawStandings(float t, float left, float all) {
    const State& s = Get();
    const Fresh fr = TakeFresh();
    const int champ = Champion();
    const float champAt = NextAt() + (TopTied() ? kTieFor : 0.f);
    const bool won = champ >= 0 && t >= champAt, settled = t >= SlideEnd();
    char b[48];
    Ground(t, 80, 258, won ? Fade(Light(Col(champ), 0.5f), 0.16f) : 0);
    Q(396, 24, 1576, 24, 1546, 124, 366, 124, 0xA0000000); Q(386, 14, 1566, 14, 1536, 110, 356, 110, kNight); Q(359, 102, 1539, 102, 1536, 110, 356, 110, kGold);
    menuovl::StyledText(960, 32, "ROUND ROBIN", 8, kWhite, kGold, kEdge, kDepth, 1);
    if (champ >= 0) strcpy_s(b, "FINAL STANDINGS");
    else if (s.oneByOne) _snprintf_s(b, _TRUNCATE, "AFTER FIGHT %d OF 15", s.doneFights);
    else _snprintf_s(b, _TRUNCATE, "AFTER ROUND %d OF 5", s.doneFights / kPairs);
    Ribbon(280, 136, b); Ribbon(800, 136, "WINS"); Ribbon(1150, 136, "PTS");

    const float u = Ease(t, SlideAt(), SlideEnd());
    float y[kPlayers]; int from[kPlayers], to[kPlayers];
    for (int p = 0; p < kPlayers; p++) { from[p] = Find(s.before, p).rank - 1; to[p] = Find(s.now, p).rank - 1; y[p] = RowY(from[p] + (to[p] - from[p]) * u); }
    if (u > 0 && u < 1)   // speed lines, seen in the gaps between the rows
        for (int p = 0; p < kPlayers; p++) for (int k = 0; k < 3 && from[p] != to[p]; k++) {
            const float ly = to[p] < from[p] ? y[p] + 124 + k * 14 : y[p] - 16 - k * 14;
            menuovl::Rect(kCardX + 30 + k * 70, ly, 1090.f - k * 70, ly + 8, Fade(Col(p), 0.65f - k * 0.15f));
        }
    for (int step = kPlayers; step >= -kPlayers; step--)   // the ones that climb are drawn last, on top
        for (int p = 0; p < kPlayers; p++) if (to[p] - from[p] == step)
            TableRow(fr, p, y[p], (u > 0 ? to[p] : from[p]) + 1, u > 0 ? -step : 0, t, won && p == champ);
    if (settled)
        for (int r = 0; r + 1 < kPlayers; r++) {
            if (s.now[r].wins != s.now[r + 1].wins) continue;
            TieBracket(r);
            if (champ < 0) continue;
            char why[40], line[64];
            TieText(why, s.now[r], s.now[r + 1]);
            _snprintf_s(line, _TRUNCATE, "TIE-BREAK:  %s", why);
            Ribbon(930, RowY(float(r)) + 106, line, kGold, kInk, 30);
        }
    if (champ < 0) {
        menuovl::Rect(60, 1038, 78, 1044, kGold); menuovl::Rect(60, 1062, 78, 1068, kGold); menuovl::Rect(72, 1038, 78, 1068, kGold);
        Txt(96, 1032, "Tied on points: their own fight decides, then the health left over all fights", 30, kSoft, 0, false);
    }
    if (won) {
        const float d = t - champAt;
        Ribbon(kGC, 136, "CHAMPION");
        ChampWon(Box{1380, 200, 380, 440}, champ, d);
        _snprintf_s(b, _TRUNCATE, "%dP WINS", champ + 1);
        menuovl::StyledText(kGC, 690, b, 8, kWhite, Col(champ), kEdge, 0xFF14306A, 1);
        menuovl::StyledText(kGC, 772, "IT ALL!", 8, kWhite, kGold, kEdge, 0xFF14306A, 1);
        Trophy(kGC, 872, 0.62f); Star(kGC - 120, 940, 34, kGold); Star(kGC + 120, 940, 34, kGold);
        Confetti(d);
    } else {
        const bool tie = champ >= 0 && t >= NextAt();
        Grid(fr, t, tie && s.now[0].why == kByHeadToHead ? s.now[0].player : -1, tie ? s.now[1].player : -1);
        if (tie) TieBox();
        else if (champ >= 0 || t < NextAt()) ResultsBox(fr, t);
        else NextBox(left, all);
    }
    Mask();
}

// Three fights at once: the two free bottom corners. Left this round's fights, right the standings as they are right now.
void DrawPanels(const int hp[3][2], const int winner[3], bool fighting) {
    const State& s = Get();
    if (s.round >= kRounds) return;
    constexpr float y0 = 552, y1 = 1068;
    char b[32];
    menuovl::Rect(0, 540, 480, kH, 0xFF05040F); menuovl::Rect(1440, 540, kW, kH, 0xFF05040F);
    float x0 = 12, x1 = 468;
    _snprintf_s(b, _TRUNCATE, "ROUND %d OF 5", s.round + 1); Panel(x0, y0, x1, y1, b);
    for (int k = 0; k < kPairs; k++) {
        const float y = y0 + 86 + k * 146, mid = (x0 + x1) / 2;
        const int w = winner[k];
        if (k) menuovl::Rect(x0 + 16, y - 10, x1 - 16, y - 7, 0x40FFFFFF);
        for (int side = 0; side < 2; side++) {
            const int p = Pair(s.round, k, side);
            const float cx = side ? x1 - 118 : x0 + 18;
            if (w >= 0 && w != side) Dim(cx, y, 100, 78, p); else Chip(cx, y, 100, 78, p);
            if (!Human(p)) Txt(cx + 50, y + 84, "CPU", 30, kSoft, 1, false);
        }
        if (w >= 0) {
            const int p = Pair(s.round, k, w);
            _snprintf_s(b, _TRUNCATE, "%dP WINS", p + 1);
            menuovl::StyledText(mid - 4, y + 2, b, 4.2f, kWhite, Col(p), kBlack, Dark(Col(p), 0.4f), 1);
            Txt(mid, y + 46, "1 point", 34, kGold, 1);
            _snprintf_s(b, _TRUNCATE, "%d%% health left", Percent(hp[k][w])); Txt(mid, y + 88, b, 30, kWhite, 1);
        } else {
            Txt(mid, y - 6, "VS", 40, kWhite, 1);
            if (fighting) { Bar(x0 + 144, y + 46, mid - 8, y + 74, hp[k][0], true); Bar(mid + 8, y + 46, x1 - 144, y + 74, hp[k][1], false); }
        }
    }
    x0 = 1452; x1 = 1908;
    Panel(x0, y0, x1, y1, "STANDINGS");
    int pts[kPlayers] = {}, order[kPlayers]; bool fresh[kPlayers] = {};
    for (int r = 0; r < kPlayers; r++) { order[r] = s.now[r].player; pts[order[r]] = s.now[r].wins; }
    for (int k = 0; k < kPairs; k++) if (winner[k] >= 0) { const int p = Pair(s.round, k, winner[k]); pts[p]++; fresh[p] = true; }
    std::stable_sort(order, order + kPlayers, [&](int a, int c) { return pts[a] > pts[c]; });
    static float at[kPlayers]; static DWORD last = 0;   // the rows glide to their places
    const DWORD now = GetTickCount();
    const float step = now - last > 500 ? 1.f : (std::min)(1.f, float(now - last) / 90.f);
    last = now;
    for (int r = 0; r < kPlayers; r++) {
        const int p = order[r];
        at[p] += (float(r) - at[p]) * step;
        const float y = y0 + 80 + at[p] * 71;
        Digits(x0 + 14, y + 9, r + 1, 6, r == 0 ? kGold : kSoftBlue, kDepth);
        Chip(x0 + 68, y, 96, 58, p);
        for (int k = 0; k < kRounds; k++) {
            const float x = x0 + 182 + k * 44;
            if (k < pts[p]) {
                if (fresh[p] && k == pts[p] - 1) menuovl::Rect(x - 8, y + 3, x + 44, y + 55, kGold);
                menuovl::Rect(x - 4, y + 7, x + 40, y + 51, kBlack); menuovl::RectV(x, y + 11, x + 36, y + 47, Light(Col(p), 0.18f), Dark(Col(p), 0.60f));
            } else { menuovl::Rect(x - 2, y + 9, x + 38, y + 49, 0x50A8B8FF); menuovl::Rect(x, y + 11, x + 36, y + 47, 0xFF10143C); }
        }
        _snprintf_s(b, _TRUNCATE, "%d", pts[p]); Txt(x1 - 14, y - 4, b, 60, kWhite, 2);
    }
}

void DrawTags() {   // One at a Time: which fight this is, and the one after it
    const int n = NextFight();
    if (n < 0 || n >= kFights) return;
    char b[32];
    _snprintf_s(b, _TRUNCATE, "FIGHT %d OF 15", n + 1); TopTag(false, b);
    if (n + 1 < kFights) TopTag(true, "THEN", Nth(n + 1).p[0], Nth(n + 1).p[1]);
}

bool DrawCover(float t, float in, float out) {
    if (Get().round >= kRounds) return false;
    if (Get().oneByOne) FightCover(t, in, out); else RoundCover(t, in, out);
    Mask();
    return true;
}

void DrawResults(float X0, float Y0, float X1, float Y1, float t) {
    const State& s = Get();
    menuovl::RectV(X0, Y0, X1, Y1, 0xFF1C1F78, 0xFF0E1244);
    for (float x = X0 + 150; x + 120 < X1; x += 150) Q(x + 60, Y0, x + 120, Y0, x - 60, Y1, x - 120, Y1, 0x0AFFFFFF);
    menuovl::Frame(X0, Y0, X1, Y1, 3, 0x60FFFFFF);
    const int champ = Champion();
    if (champ < 0) return;
    const uint32_t col = Col(champ);
    char b[48];
    _snprintf_s(b, _TRUNCATE, Human(champ) ? "%dP IS THE CHAMPION!" : "CPU %dP IS THE CHAMPION!", champ + 1);
    menuovl::StyledText((X0 + X1) / 2, Y0 + 20, b, 8, kWhite, col, kEdge, kDepth, 1);
    const float cx = X0 + 34, cy = Y0 + 116, cs = 340;
    menuovl::Rect(cx - 12, cy - 12, cx + cs + 12, cy + cs + 12, kBlack); menuovl::Rect(cx - 7, cy - 7, cx + cs + 7, cy + cs + 7, kGold);
    menuovl::RectV(cx, cy, cx + cs, cy + cs, Light(col, 0.30f), Dark(col, 0.50f));
    Burst(cx + cs / 2, cy + cs / 2, 168, 16, Fade(Light(col, 0.75f), 0.42f), 0.3f + t * 0.3f);
    Partners(champ, cx + 6, cy + 4, 328, false, kBoxLay2, kBoxLay3);
    const float in2 = TeamSize(champ) == 2 ? 12.f : 0.f;
    Whole(champ, cx + 14 + in2, cy + 12, 328, 0x90000000); Whole(champ, cx + 6 + in2, cy + 4, 328, kWhite);
    Trophy(cx + cs - 30, cy + cs - 96, 0.5f);
    Txt(cx, cy + cs + 22, "ROUND ROBIN", 34, kSteel, 0, false);
    _snprintf_s(b, _TRUNCATE, s.now[0].wins == 1 ? "%d win out of 5" : "%d wins out of 5", s.now[0].wins); Txt(cx, cy + cs + 62, b, 40, kWhite, 0);
    const float bx = X0 + 414;
    Ribbon(bx + 400, Y0 + 100, "WINS", kGold, kInk, 28); Ribbon(bx + 694, Y0 + 100, "PTS", kGold, kInk, 28);
    for (int r = 0; r < kPlayers; r++) {
        if (t < 0.25f + r * 0.08f) break;
        const Row& q = s.now[r];
        const float y = Y0 + 152 + r * 72;
        Digits(bx, y + 8, r + 1, 6, r == 0 ? kGold : kSoftBlue, kDepth);
        Chip(bx + 56, y, 104, 56, q.player);
        for (int k = 0; k < kRounds; k++) Slot(bx + 186 + k * 88, y + 2, 76, 52);
        int k = 0;
        for (int n = 0; n < kFights; n++) if (Winner(Nth(n)) == q.player) Block(bx + 186 + k++ * 88, y + 2, 76, 52, q.player, Loser(Nth(n)), false);
        _snprintf_s(b, _TRUNCATE, "%d", q.wins); Txt(bx + 694, y - 6, b, 62, kWhite, 1);
        if (r + 1 < kPlayers && q.wins == s.now[r + 1].wins) {
            char why[40]; TieText(why, q, s.now[r + 1]);
            Txt(bx + 746, y - 2, "TIE-BREAK", 26, kGold, 0, false); Txt(bx + 746, y + 26, why, 26, kWhite, 0);
        }
    }
}

}  // namespace robin
