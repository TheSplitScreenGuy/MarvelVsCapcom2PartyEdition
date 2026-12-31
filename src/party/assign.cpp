#include "testkeys.h"
#include "assign.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "cursor.h"
#include "input.h"
#include "menuovl.h"
#include "selgame.h"

namespace assign {
namespace {

void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char b[300];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(b);
}

// Collection pad bits (raw buttons). Test pads send MvC2 bits, which line up: LK = A, HK = B, HP = Y.
constexpr uint32_t kUp = 0x10, kRight = 0x20, kDown = 0x40, kLeft = 0x80;
constexpr uint32_t kA = 0x4000, kB = 0x2000, kY = 0x1000, kStart = 0x08, kBack = 0x01;
constexpr uint32_t kLB = 0x0100, kRB = 0x0200;

struct Entry {
    std::string key, label, name;
    int kind = 0;
    int team = 0;        // 0 = middle (not playing), 1 / 2
    int order = 0;       // position inside the team
    uint32_t prev = 0;   // pad word last frame
    uint32_t now = 0;
    bool backArm = false;   // Select went down alone: its release opens the Buttons page
};

bool g_open = false;
bool g_keep = false;          // went back to the settings list: the next Open keeps this arrangement
int g_size[3] = {0, 3, 3};   // slots per team (index 1 / 2)
bool g_simul = false, g_training = false, g_kb = false;
bool g_teamPlay = false;   // Team Play: every seat is its own hero, so an empty one is a CPU fighter (not the team lead)
// Hero Clash: six separate fighter seats, left column 1P 2P 3P, right column 4P 5P 6P (no teams). The first
// selgame::ClashFighters() seats fight (a joined controller or the CPU); the others are "No fighter".
bool g_clash = false;
// Boss Clash (TheSplitScreenGuy 2026-12-30): five seats left, the boss's right, as tall as the five together. "whoever takes the right slot is the boss".
bool g_boss = false;
constexpr int kBossSeats[5] = {0, 2, 3, 4, 5};   // the left seats' players; the boss is selgame::kBossRec
bool g_arcade = false, g_arcBrawl = false;   // Party Edition Arcade: Team 1 only, Team 2 = the arcade's CPU
std::string g_lastActive;   // key of the controller that last acted on Not Playing / pressed Start
std::vector<Entry> g_e;                  // joined controllers
std::vector<std::pair<std::string, uint32_t>> g_waitPrev;   // not joined: key -> last word
int g_waiting = 0;                       // attached controllers not joined
bool g_kEnter = true, g_kEsc = true, g_kTab = true;   // keyboard keys held last frame
bool g_kMinus = true, g_kPlus = true;
std::string g_msg;
DWORD g_msgUntil = 0;

bool Focused() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}
bool Key(int vk) { return testkeys::Held(vk) || (Focused() && (GetAsyncKeyState(vk) & 0x8000) != 0); }   // (+ test scripts, testkeys.h)

std::vector<Entry*> Team(int t) {
    std::vector<Entry*> v;
    for (auto& e : g_e) if (e.team == t) v.push_back(&e);
    std::sort(v.begin(), v.end(), [](Entry* a, Entry* b) { return a->order < b->order; });
    return v;
}

// Seats a column takes controllers on: the team size, or (Hero Clash) the active fighter seats in it.
int Cap(int t) {
    if (t == 0) return 1000;
    if (!g_clash) return g_size[t];
    if (g_boss) return t == 1 ? selgame::BossChallengers() : 1;
    int n = selgame::ClashFighters() - (t - 1) * 3;
    return n < 0 ? 0 : n > 3 ? 3 : n;
}

// Knockout tournament (TheSplitScreenGuy 2026-12-29: people and CPUs "in the slots that they want"): any slot can stay empty (= a CPU),
// so an entry's order is its slot, with gaps. The other modes fill each side from the top.
bool FreeSlots() { return g_simul && !g_clash && !g_arcade && selgame::TournamentChosen(); }

// A tournament's slots stay with tournaments (TheSplitScreenGuy 2026-12-29: "when they switch game modes ... it doesn't persist"): the
// usual seats are put aside when a tournament's screen opens and come back with the next other mode; party.ini keeps the usual ones.
struct Seats { bool ok = false, kb = false; std::vector<std::pair<std::string, int>> pads; };
Seats g_usual, g_tour;
bool g_wasFree = false;   // the last Open was a tournament's
bool SeatIn(const Seats& s, const std::string& key, int* player) {
    for (const auto& p : s.pads) if (p.first == key) { *player = p.second; return true; }
    return false;
}

void Renumber(int t) {
    auto v = Team(t);
    if (t > 0 && FreeSlots()) {
        bool used[3] = {};
        std::vector<Entry*> homeless;
        for (Entry* e : v) {
            if (e->order >= 0 && e->order < 3 && !used[e->order]) used[e->order] = true;
            else homeless.push_back(e);
        }
        for (Entry* e : homeless) {
            int s = 0;
            while (s < 3 && used[s]) s++;
            if (s < 3) { used[s] = true; e->order = s; }
            else { e->team = 0; e->order = 1000; }
        }
        return;
    }
    for (int i = 0; i < (int)v.size(); i++) v[i]->order = i;
}

void MoveTo(Entry& e, int t, bool front = false) {
    int from = e.team;
    e.team = t;
    e.order = front ? -1 : 1000;
    Renumber(from);
    Renumber(t);
}

void Say(const char* s) { g_msg = s; g_msgUntil = GetTickCount() + 1500; }

// The collection's menu sounds: FUN_14006C6A0([0x142EBC010], id), as its list windows (kind 3, like the
// Versus Settings popup) play them: 0x10 cursor move, 0x0F confirm, 0x11 back / cancel.
enum { kSeMove = 0x10, kSeConfirm = 0x0F, kSeBack = 0x11 };
void Se(int id) {
    __try {
        void* snd = *reinterpret_cast<void**>(0x142EBC010);
        if (snd) reinterpret_cast<void (*)(void*, int)>(0x14006C6A0)(snd, id);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

std::string Label(const input::PadInfo& p, int devNo) {
    char b[32];
    if (p.kind == input::kPadKeyboard) return "Keyboard";
    if (p.kind == input::kPadTest) { _snprintf_s(b, sizeof(b), _TRUNCATE, "Test %s", p.key + 4); return b; }
    _snprintf_s(b, sizeof(b), _TRUNCATE, "Pad %d", devNo);
    return b;
}

// Puts a newly listed controller where its seat says (team slot), else in the middle.
void Place(Entry& e, int player) {
    e.team = 0;
    e.order = 1000;
    if (player >= 0) {
        int t = player % 2 + 1, slot = player / 2;
        if (g_boss) { t = player == selgame::kBossRec ? 2 : 1; slot = t == 2 ? 0 : player ? player - 1 : 0; }
        else if (g_clash) { t = player / 3 + 1; slot = player % 3; }
        if (slot < Cap(t)) {
            bool taken = false;
            for (auto& o : g_e) if (&o != &e && o.team == t && o.order == slot) taken = true;
            if (!taken) { e.team = t; e.order = slot; }
        }
    }
}

void SetKeyboard(bool on) {
    g_kb = on;
    g_e.erase(std::remove_if(g_e.begin(), g_e.end(), [](const Entry& e) { return e.kind == input::kPadKeyboard; }),
              g_e.end());
    if (on) {
        auto t1 = Team(1);
        if ((int)t1.size() >= Cap(1) && !t1.empty()) MoveTo(*t1.back(), 0);   // make room
        if (FreeSlots()) for (Entry* o : Team(1)) if (o->order == 0) o->order = 1000;   // (1P is the keyboard's: the next free slot)
        Entry k;
        k.key = "KEYBOARD";
        k.label = "Keyboard";
        k.name = "Keyboard";
        k.kind = input::kPadKeyboard;
        k.team = 1;
        k.order = FreeSlots() ? 0 : -1;
        g_e.push_back(k);
    }
    Renumber(1);
}

// Refresh the controller list from the input layer; new pads wait for Start (unless remembered).
void Sync() {
    input::PadInfo pads[24];
    int n = input::Pads(pads, 24);
    // Drop controllers that went away.
    g_e.erase(std::remove_if(g_e.begin(), g_e.end(),
                             [&](const Entry& e) {
                                 if (e.kind == input::kPadKeyboard) return false;
                                 for (int i = 0; i < n; i++) if (e.key == pads[i].key) return false;
                                 return true;
                             }),
              g_e.end());
    for (int t = 0; t < 3; t++) Renumber(t);
    g_waiting = 0;
    std::vector<std::pair<std::string, uint32_t>> waitNext;
    int devNo = 0;
    for (int i = 0; i < n; i++) {
        const input::PadInfo& p = pads[i];
        if (p.kind == input::kPadDevice) devNo++;
        if (p.kind == input::kPadKeyboard) continue;
        Entry* e = nullptr;
        for (auto& x : g_e) if (x.key == p.key) e = &x;
        if (e) {
            e->prev = e->now;
            e->now = p.pad;
            e->label = Label(p, devNo);
            continue;
        }
        uint32_t prev = p.pad;
        for (auto& w : g_waitPrev) if (w.first == p.key) prev = w.second;
        // Test pads (ptest has no Start button) join right away, unless they left with Select + Start.
        bool join = (p.pad & kStart) && !(prev & kStart) && !(p.pad & kBack);
        if (p.kind == input::kPadTest) {
            bool waiting = false;
            for (auto& w : g_waitPrev) if (w.first == p.key) waiting = true;
            if (!waiting) join = true;
        }
        if (join) {
            Entry ne;
            ne.key = p.key;
            ne.name = p.name;
            ne.kind = p.kind;
            ne.label = Label(p, devNo);
            ne.prev = ne.now = p.pad;
            g_e.push_back(ne);
            Place(g_e.back(), -1);
            Renumber(0);
            Logf("controllers screen: %s joined", ne.label.c_str());
            if (p.kind != input::kPadTest) Se(kSeConfirm);
        } else {
            g_waiting++;
            waitNext.push_back({p.key, p.pad});
        }
    }
    g_waitPrev.swap(waitNext);
}

// The controller whose Start / B / Y run the screen: Team 1's first pad, else Team 2's. The keyboard as
// player 1 is skipped (it has Enter / Esc / Tab), so a pad can still turn "P1 on keyboard" off again.
Entry* Leader() {
    for (int t = 1; t <= 2; t++)
        for (Entry* e : Team(t))
            if (e->kind != input::kPadKeyboard) return e;
    return nullptr;
}

int Player(int team, int slot) { return g_boss ? (team == 2 ? selgame::kBossRec : kBossSeats[slot]) : g_clash ? (team - 1) * 3 + slot : slot * 2 + (team - 1); }

// Hero Clash: n fighters (2..6); controllers on seats that stop fighting go back to Not Playing. Saved to
// party.ini [clash] fighters.
// Boss Clash: n - 1 challengers, saved as [clash] challengers.
void SetFighters(int n) {
    if (g_boss) selgame::SetBossChallengers(n - 1);
    else selgame::SetClashFighters(n);
    for (int t = 1; t <= 2; t++) {
        auto v = Team(t);
        for (int i = Cap(t); i < (int)v.size(); i++) if (v[i]->kind != input::kPadKeyboard) v[i]->team = 0;
        Renumber(t);
    }
    Renumber(0);
    const std::wstring& ini = input::IniPath();
    if (!ini.empty()) {
        wchar_t b[8];
        swprintf_s(b, L"%d", g_boss ? selgame::BossChallengers() : selgame::ClashFighters());
        WritePrivateProfileStringW(L"clash", g_boss ? L"challengers" : L"fighters", b, ini.c_str());
    }
    Logf("controllers screen: %d fighters", selgame::ClashFighters());
}

// ---- drawing (styled after the collection's own menus: red title banners with chevron ends, blue
// panels with a faint chevron pattern, gold "selected row" highlight, purple help bar) ---------------------
constexpr uint32_t kWhite = 0xFFFFFFFF, kSoft = 0xFFC8D2F0, kMuted = 0xFF8A98C8, kDimText = 0xFF6A78A8;
constexpr float kWinX0 = 90, kWinX1 = 1830, kWinY0 = 60, kWinY1 = 990;
constexpr float kColX[3] = {795, 140, 1200};   // middle, team 1, team 2 (left edges)
constexpr float kColW[3] = {330, 580, 580};
constexpr float kHeadY = 205, kSlotY = 290, kSlotH = 156, kSlotGap = 26;

uint32_t WithAlpha(uint32_t c, uint32_t a) { return (c & 0x00FFFFFF) | (a << 24); }

// The collection's title banner: a bar lighter towards the ends, light chevron notches at both ends.
enum BannerStyle { kRed, kGold, kBlue, kGrey };
void Banner(float x0, float y0, float x1, float y1, const char* text, float size, BannerStyle st = kRed) {
    float h = y1 - y0, n = h * 0.55f, mid = (x0 + x1) / 2;
    struct Look { uint32_t edge, core, notch, text; bool shadow; };
    static const Look kLooks[] = {
        {0xFFF2606C, 0xFFE3141F, 0xFFF7D0D4, 0xFF1A0006, false},   // red (the collection's)
        {0xFFF4E2A6, 0xFFC9952F, 0xFFFFF4D6, 0xFF2A1600, false},   // gold (the selected-row colours)
        {0xFF6EA8F2, 0xFF1A56C4, 0xFFD6E6FF, 0xFFFFFFFF, true},    // blue
        {0xFF7C8CC0, 0xFF4A5A90, 0xFFD8E0F8, 0xFFFFFFFF, true},    // grey-blue
    };
    const Look& lk = kLooks[st];
    bool red = st == kRed;
    (void)red;
    uint32_t edge = lk.edge, core = lk.core;
    menuovl::RectH(x0 + n, y0, mid, y1, edge, core);
    menuovl::RectH(mid, y0, x1 - n, y1, core, edge);
    // Fine diagonal hatching near the ends (as the game's banner art).
    for (int i = 0; i < 7; i++) {
        float o = n + 8 + i * 13;
        float l[8] = {x0 + o, y0, x0 + o + 6, y0, x0 + o + 6 - h * 0.35f, y1, x0 + o - h * 0.35f, y1};
        float r[8] = {x1 - o, y0, x1 - o - 6, y0, x1 - o - 6 + h * 0.35f, y1, x1 - o + h * 0.35f, y1};
        menuovl::Quad(l, 0x30FFFFFF);
        menuovl::Quad(r, 0x30FFFFFF);
    }
    // Chevron ends: a notch cut into the bar end, filled with a white ">" / "<".
    uint32_t notch = lk.notch;
    float ln[8] = {x0, y0, x0 + n, y0, x0 + n * 2, (y0 + y1) / 2, x0 + n, y1};
    float ln2[8] = {x0, y0, x0 + n, (y0 + y1) / 2, x0, y1, x0 + n * 0.0f, y1};
    menuovl::Quad(ln, edge);
    menuovl::Tri(x0, y0, x0 + n * 0.9f, (y0 + y1) / 2, x0, y1, notch);
    (void)ln2;
    float rn[8] = {x1, y0, x1 - n, y0, x1 - n * 2, (y0 + y1) / 2, x1 - n, y1};
    menuovl::Quad(rn, edge);
    menuovl::Tri(x1, y0, x1 - n * 0.9f, (y0 + y1) / 2, x1, y1, notch);
    if (text) menuovl::FontText(mid, y0 + (h - size) / 2, text, size, lk.text, 1, lk.shadow);
}

// Big faint ">" chevrons across a panel (the collection's background motif).
void Chevrons(float x0, float y0, float x1, float y1, uint32_t c) {
    float h = y1 - y0, arm = 70, depth = h * 0.18f;
    for (float x = x0 + 40; x + depth + arm < x1; x += 230) {
        float m = (y0 + y1) / 2;
        float a[8] = {x, y0, x + arm, y0, x + arm + depth, m, x + depth, m};
        float b[8] = {x + depth, m, x + arm + depth, m, x + arm, y1, x, y1};
        menuovl::Quad(a, c);
        menuovl::Quad(b, c);
    }
}

// Row backgrounds: normal list row, the gold "selected" row, and an empty (dim) row.
void RowNormal(float x0, float y0, float x1, float y1) {
    menuovl::RectV(x0, y0, x1, y1, 0xE0425A9E, 0xE0324682);
    menuovl::Frame(x0, y0, x1, y1, 2, 0x707C9CE0);
}
void RowSelected(float x0, float y0, float x1, float y1) {
    float a = x0 + (x1 - x0) * 0.22f, b = x1 - (x1 - x0) * 0.22f;
    menuovl::RectH(x0, y0, a, y1, 0xF0D9C994, 0xF08A5A2E);
    menuovl::RectH(a, y0, b, y1, 0xF08A5A2E, 0xF08A5A2E);
    menuovl::RectH(b, y0, x1, y1, 0xF08A5A2E, 0xF0D9C994);
    menuovl::RectV(x0, y0, x1, y0 + (y1 - y0) * 0.45f, 0x30FFFFFF, 0x00FFFFFF);
    menuovl::Frame(x0, y0, x1, y1, 2, 0xFFE8CC78);
}
void RowEmpty(float x0, float y0, float x1, float y1) {
    menuovl::Rect(x0, y0, x1, y1, 0xB0182450);
    menuovl::Frame(x0, y0, x1, y1, 2, 0x603A4C88);
}

// The collection's lavender value arrows.
void Arrow(float cx, float cy, float s, bool right, uint32_t c = 0xFFB4B4FF) {
    float d = right ? 1.f : -1.f;
    menuovl::Tri(cx - d * s * 0.5f, cy - s * 0.6f, cx + d * s * 0.6f, cy, cx - d * s * 0.5f, cy + s * 0.6f, 0xFF4040A0);
    menuovl::Tri(cx - d * s * 0.4f, cy - s * 0.45f, cx + d * s * 0.45f, cy, cx - d * s * 0.4f, cy + s * 0.45f, c);
}

// Controller / keyboard icon, about 100 x 66 canvas px at s = 1, top-left (x, y). Anti-aliased sprites.
void PadIcon(float x, float y, float s, uint32_t body, bool keyboard) {
    uint32_t dark = 0xFF22284A;
    float w = 100 * s;
    if (keyboard) {
        float h = w / menuovl::SpriteAspect(menuovl::kSprKeyBody);
        float ky = y + (66 * s - h) / 2;
        menuovl::Sprite(menuovl::kSprKeyBody, x, ky, x + w, ky + h, body);
        menuovl::Sprite(menuovl::kSprKeyDetail, x, ky, x + w, ky + h, dark);
        return;
    }
    float h = w / menuovl::SpriteAspect(menuovl::kSprPadBody);   // 192 x 128 sprite cell
    float k = w / 192.f;
    menuovl::Sprite(menuovl::kSprPadBody, x, y, x + w, y + h, body);
    menuovl::Sprite(menuovl::kSprPadDetail, x, y, x + w, y + h, dark);
    struct Btn { float cx, cy; uint32_t c; };
    const Btn btn[4] = {{142, 30, 0xFFE8C23A}, {127, 46, 0xFF3D78E6}, {157, 46, 0xFFE04848}, {142, 62, 0xFF46B848}};
    for (const Btn& b : btn) {
        float r = 8.5f * k;
        menuovl::Sprite(menuovl::kSprCircle, x + b.cx * k - r, y + b.cy * k - r, x + b.cx * k + r, y + b.cy * k + r, b.c);
    }
}

// A key prompt like the collection's button icons: light rounded-looking box with a dark label.
float KeyCap(float x, float y, const char* key, float h) {
    float w = menuovl::FontWidth(key, h * 0.62f) + h * 0.55f;
    menuovl::Rect(x + 2, y, x + w - 2, y + h, 0xFFE4E6EE);
    menuovl::Rect(x, y + 2, x + w, y + h - 2, 0xFFE4E6EE);
    menuovl::RectV(x + 2, y + h * 0.55f, x + w - 2, y + h, 0x00000000, 0x40000000);
    menuovl::FontText(x + w / 2, y + h * 0.17f, key, h * 0.62f, 0xFF202436, 1, false);
    return w;
}

// A crown (the boss's mark), its middle at cx, its foot at y1.
void Crown(float cx, float y1, float w, uint32_t c) {
    const float h = w * 0.62f, y0 = y1 - h, hw = w / 2, band = h * 0.24f;
    menuovl::Rect(cx - hw, y1 - band, cx + hw, y1, c);
    menuovl::Tri(cx - hw, y1 - band, cx - hw, y0 + h * 0.12f, cx - hw * 0.28f, y1 - band, c);
    menuovl::Tri(cx - hw * 0.55f, y1 - band, cx, y0, cx + hw * 0.55f, y1 - band, c);
    menuovl::Tri(cx + hw * 0.28f, y1 - band, cx + hw, y0 + h * 0.12f, cx + hw, y1 - band, c);
}
// Boss Clash: the one seat on the right, as tall as the five on the left.
constexpr float kBossRowH = 92, kBossRowGap = 15;
void DrawBossSlot(const Entry* e) {
    const float x0 = kColX[2], x1 = x0 + kColW[2], y0 = kSlotY, y1 = y0 + 5 * kBossRowH + 4 * kBossRowGap, cx = (x0 + x1) / 2;
    const uint32_t pc = cursor::ColorArgb(selgame::kBossRec);
    if (e && e->now) RowSelected(x0, y0, x1, y1);
    else RowNormal(x0, y0, x1, y1);
    menuovl::RectV(x0 + 2, y0 + 2, x1 - 2, y0 + 150, WithAlpha(pc, e ? 0xE0 : 0x90), WithAlpha(pc, e ? 0x70 : 0x40));
    Crown(cx - 132, y0 + 108, 96, 0xFFFFD040);
    menuovl::FontText(cx + 58, y0 + 32, "BOSS", 88, e ? kWhite : kSoft, 1);
    if (e) {
        PadIcon(cx - 95, y0 + 196, 1.9f, e->now ? 0xFFFFFFFF : 0xFFC8D0E8, e->kind == input::kPadKeyboard);
        menuovl::FontText(cx, y0 + 346, (e->label + "  -  2P").c_str(), 46, kWhite, 1);
        menuovl::FontText(cx, y0 + 404, e->name.substr(0, 34).c_str(), 28, e->now ? 0xFFFFF2D0 : kSoft, 1);
    } else {
        menuovl::FontText(cx, y0 + 236, "CPU", 84, kMuted, 1);
        menuovl::FontText(cx, y0 + 346, "Take this seat to be the boss", 32, kMuted, 1);
    }
    menuovl::FontText(cx, y1 - 52, "Wears super armor until you break it", 28, kSoft, 1);
}
void DrawBossRow(int slot, const Entry* e) {   // a seat of the five
    const float x0 = kColX[1], x1 = x0 + kColW[1], y0 = kSlotY + slot * (kBossRowH + kBossRowGap), y1 = y0 + kBossRowH, tagW = 100;
    const int pl = Player(1, slot);
    const uint32_t pc = cursor::ColorArgb(pl);
    char tag[8];
    _snprintf_s(tag, sizeof(tag), _TRUNCATE, "%dP", pl + 1);
    if (slot >= Cap(1)) {   // switched off (LB / RB)
        RowEmpty(x0, y0, x1, y1);
        menuovl::Rect(x0 + 2, y0 + 2, x0 + tagW, y1 - 2, 0x60303C70);
        menuovl::FontText(x0 + tagW / 2, y0 + (kBossRowH - 50) / 2, tag, 50, kDimText, 1, false);
        menuovl::FontText(x0 + tagW + 30, y0 + (kBossRowH - 38) / 2, "Off", 38, kDimText);
        return;
    }
    if (e && e->now) RowSelected(x0, y0, x1, y1);
    else RowNormal(x0, y0, x1, y1);
    menuovl::RectV(x0 + 2, y0 + 2, x0 + tagW, y1 - 2, WithAlpha(pc, e ? 0xE0 : 0x90), WithAlpha(pc, e ? 0x90 : 0x50));
    menuovl::FontText(x0 + tagW / 2, y0 + (kBossRowH - 50) / 2, tag, 50, e ? kWhite : kSoft, 1);
    if (e) {
        PadIcon(x0 + tagW + 20, y0 + (kBossRowH - 53) / 2, 0.8f, e->now ? 0xFFFFFFFF : 0xFFC8D0E8, e->kind == input::kPadKeyboard);
        menuovl::FontText(x0 + tagW + 120, y0 + 12, e->label.c_str(), 36, kWhite);
        menuovl::FontText(x0 + tagW + 120, y0 + 54, e->name.substr(0, 30).c_str(), 24, e->now ? 0xFFFFF2D0 : kSoft);
    } else
        menuovl::FontText(x0 + tagW + 30, y0 + (kBossRowH - 38) / 2, "CPU", 38, kMuted);
}

void DrawSlot(int t, int slot, const Entry* e, bool teamEmpty, const Entry* lead) {
    float x0 = kColX[t], x1 = x0 + kColW[t];
    float y0 = kSlotY + slot * (kSlotH + kSlotGap), y1 = y0 + kSlotH;
    int pl = Player(t, slot);
    uint32_t pc = cursor::ColorArgb(pl);
    char tag[8];
    _snprintf_s(tag, sizeof(tag), _TRUNCATE, "%dP", pl + 1);
    constexpr float kTagW = 118;
    if (e) {
        if (e->now) RowSelected(x0, y0, x1, y1);   // lights up while that controller is pressed
        else RowNormal(x0, y0, x1, y1);
        menuovl::RectV(x0 + 2, y0 + 2, x0 + kTagW, y1 - 2, WithAlpha(pc, 0xE0), WithAlpha(pc, 0x90));
        menuovl::FontText(x0 + kTagW / 2, y0 + (kSlotH - 64) / 2, tag, 64, kWhite, 1);
        PadIcon(x0 + kTagW + 22, y0 + (kSlotH - 66) / 2, 1.0f, e->now ? 0xFFFFFFFF : 0xFFC8D0E8,
                e->kind == input::kPadKeyboard);
        float tx = x0 + kTagW + 140;
        menuovl::FontText(tx, y0 + 22, e->label.c_str(), 46, kWhite);
        std::string nm = e->name.substr(0, 30);
        menuovl::FontText(tx, y0 + 76, nm.c_str(), 28, e->now ? 0xFFFFF2D0 : kSoft);
    } else {
        RowEmpty(x0, y0, x1, y1);
        menuovl::Rect(x0 + 2, y0 + 2, x0 + kTagW, y1 - 2, 0x60303C70);
        menuovl::FontText(x0 + kTagW / 2, y0 + (kSlotH - 64) / 2, tag, 64, kDimText, 1, false);
        if (g_clash) {
            bool fights = slot < Cap(t);
            if (fights) {   // a CPU fighter: its seat keeps the player colour (dimmer than a controller's)
                RowNormal(x0, y0, x1, y1);
                menuovl::RectV(x0 + 2, y0 + 2, x0 + kTagW, y1 - 2, WithAlpha(pc, 0x90), WithAlpha(pc, 0x50));
                menuovl::FontText(x0 + kTagW / 2, y0 + (kSlotH - 64) / 2, tag, 64, kSoft, 1);
            }
            menuovl::FontText(x0 + kTagW + 30, y0 + (kSlotH - 46) / 2, fights ? "CPU" : "No fighter", 46,
                              fights ? kMuted : kDimText);
        } else if (teamEmpty || g_simul || g_teamPlay) {
            // Simultaneous: every seat is its own screen's fighter, so an empty one is the CPU (nobody can play
            // two screens at once). Its seat keeps the player colour, as in Hero Clash (TheSplitScreenGuy 2026-12-30).
            RowNormal(x0, y0, x1, y1);
            menuovl::RectV(x0 + 2, y0 + 2, x0 + kTagW, y1 - 2, WithAlpha(pc, 0x90), WithAlpha(pc, 0x50));
            menuovl::FontText(x0 + kTagW / 2, y0 + (kSlotH - 64) / 2, tag, 64, kSoft, 1);
            menuovl::FontText(x0 + kTagW + 30, y0 + (kSlotH - 46) / 2, "CPU", 46, kMuted);
        } else {
            char b[64];
            _snprintf_s(b, sizeof(b), _TRUNCATE, "Played by %s", lead ? lead->label.c_str() : "the team lead");
            menuovl::FontText(x0 + kTagW + 30, y0 + (kSlotH - 34) / 2, b, 34, kMuted);
        }
    }
    if (g_simul) {
        char b[16];
        _snprintf_s(b, sizeof(b), _TRUNCATE, FreeSlots() ? "Match %d" : "Screen %d", slot + 1);
        menuovl::FontText(x1 - 12, y0 + 6, b, 26, kSoft, 2);
    }
}

void Draw() {
    menuovl::Begin();
    DWORD now = GetTickCount();
    // Dim the menu behind, then the window: blue gradient with the chevron motif and a light border.
    menuovl::Rect(0, 0, 1920, 1080, 0xE8060816);
    menuovl::RectV(kWinX0, kWinY0, kWinX1, kWinY1, 0xFF305EAE, 0xFF1E3A7E);
    Chevrons(kWinX0, kWinY0 + 110, kWinX1, kWinY1 - 10, 0x14FFFFFF);
    menuovl::Frame(kWinX0, kWinY0, kWinX1, kWinY1, 3, 0xC08FB4E8);
    menuovl::Frame(kWinX0 - 4, kWinY0 - 4, kWinX1 + 4, kWinY1 + 4, 2, 0x60D0C080);
    Banner(kWinX0 + 30, kWinY0 + 22, kWinX1 - 30, kWinY0 + 88, "Controllers", 48, kGold);
    char sub[80];
    if (g_arcade)
        _snprintf_s(sub, sizeof(sub), _TRUNCATE, "Arcade   |   up to %d player%s on Team 1   |   %s", g_size[1],
                    g_size[1] == 1 ? "" : "s", g_arcBrawl ? "Team Brawl" : "Tag Team");
    else if (g_boss)
        _snprintf_s(sub, sizeof(sub), _TRUNCATE, selgame::BossChallengers() == 1 ? "Versus   |   Boss Clash   |   one boss against one challenger"
                    : "Versus   |   Boss Clash   |   one boss against %d challengers", selgame::BossChallengers());
    else if (g_clash)
        _snprintf_s(sub, sizeof(sub), _TRUNCATE, "%s   |   Hero Clash   |   %d fighters, every one for themselves",
                    g_training ? "Training" : "Versus", selgame::ClashFighters());
    else
        _snprintf_s(sub, sizeof(sub), _TRUNCATE, "%s   |   %d vs %d%s", g_training ? "Training" : "Versus", g_size[1],
                    g_size[2], !g_simul ? "" : selgame::TournamentChosen() ? "   |   Knockout Tournament" : "   |   Simultaneous");
    if (FreeSlots()) _snprintf_s(sub, sizeof(sub), _TRUNCATE, selgame::RoundRobinChosen() ? "Round Robin Tournament   |   everyone fights everyone   |   empty slots are CPUs"
                                                                                         : "Knockout Tournament   |   each row is a match   |   empty slots are CPUs");
    menuovl::FontText(960, kWinY0 + 98, sub, 34, kSoft, 1);

    Entry* lead = Leader();
    for (int t = 1; t <= 2; t++) {
        auto v = Team(t);
        float x0 = kColX[t], x1 = x0 + kColW[t];
        char h[32];
        if (g_boss) {
            Banner(x0, kHeadY, x1, kHeadY + 54, t == 1 ? "Challengers" : "The Boss", 40, t == 1 ? kGold : kRed);
        } else if (g_clash) {
            // No team colours: one gold banner per column of seats, each seat in its own player colour.
            _snprintf_s(h, sizeof(h), _TRUNCATE, "Fighters  %dP - %dP", t == 1 ? 1 : 4, t == 1 ? 3 : 6);
            Banner(x0, kHeadY, x1, kHeadY + 54, h, 40, kGold);
        } else if (FreeSlots()) {   // no teams: each row is a match of round 1
            Banner(x0, kHeadY, x1, kHeadY + 54, t == 1 ? "1P / 3P / 5P" : "2P / 4P / 6P", 40, kGold);
        } else {
            _snprintf_s(h, sizeof(h), _TRUNCATE, v.empty() ? "Team %d  -  CPU" : "Team %d", t);
            Banner(x0, kHeadY, x1, kHeadY + 54, h, 40, t == 1 ? kRed : kBlue);
            menuovl::Rect(x0 + 40, kHeadY + 56, x1 - 40, kHeadY + 61, cursor::ColorArgb(t - 1));
        }
        Entry* teamLead = v.empty() ? nullptr : v[0];
        if (g_boss) {
            if (t == 2) DrawBossSlot(teamLead);
            else for (int s = 0; s < 5; s++) DrawBossRow(s, s < (int)v.size() ? v[s] : nullptr);
            continue;
        }
        for (int s = 0; s < (g_clash ? 3 : g_size[t]); s++) {
            Entry* on = nullptr;
            if (FreeSlots()) { for (Entry* e : v) if (e->order == s) on = e; }
            else if (s < (int)v.size()) on = v[s];
            DrawSlot(t, s, on, v.empty(), teamLead);
        }
        if (g_arcade && t == 2) {   // the arcade's own CPU team: no seats
            const float y0 = kSlotY, y1 = y0 + kSlotH;
            RowEmpty(x0, y0, x1, y1);
            menuovl::FontText((x0 + x1) / 2, y0 + 30, "The arcade's CPU team", 40, kMuted, 1);
            menuovl::FontText((x0 + x1) / 2, y0 + 86, "Nobody can join here", 28, kDimText, 1);
        }
    }
    // Middle: joined but not playing (left / right moves them onto a team).
    {
        float x0 = kColX[0], x1 = x0 + kColW[0];
        Banner(x0, kHeadY, x1, kHeadY + 54, "Not Playing", 36, kGrey);
        auto v = Team(0);
        float y = kSlotY;
        for (auto* e : v) {
            float y1 = y + 96;
            if (e->now) RowSelected(x0, y, x1, y1);
            else RowNormal(x0, y, x1, y1);
            Arrow(x0 + 22, (y + y1) / 2, 30, false);
            Arrow(x1 - 22, (y + y1) / 2, 30, true);
            PadIcon(x0 + 50, y + 18, 0.85f, e->now ? 0xFFFFFFFF : 0xFFC8D0E8, false);
            menuovl::FontText(x0 + 150, y + 16, e->label.c_str(), 40, kWhite);
            menuovl::FontText(x0 + 150, y + 58, g_clash || FreeSlots() ? "Left / Right: take a seat" : "Team 1  /  Team 2", 24,
                              e->now ? 0xFFFFF2D0 : kSoft);
            y += 110;
            if (y > 800) break;
        }
        // "Press Start to join" pulses gently, as the game's attract prompts do.
        float pulse = 0.55f + 0.45f * (float)((now / 8) % 128) / 127.f;
        if ((now / 1024) & 1) pulse = 1.45f - pulse;
        uint32_t pa = (uint32_t)(pulse * 255.f);
        if (g_waiting > 0) {
            char b[48];
            _snprintf_s(b, sizeof(b), _TRUNCATE, g_waiting == 1 ? "1 more controller" : "%d more controllers", g_waiting);
            menuovl::FontText((x0 + x1) / 2, y + 8, b, 30, kSoft, 1);
            menuovl::FontText((x0 + x1) / 2, y + 44, "Press Start to join", 36, WithAlpha(kWhite, pa), 1);
        } else if (v.empty()) {
            menuovl::FontText((x0 + x1) / 2, y + 8, "Press Start to join", 36, WithAlpha(kSoft, pa), 1);
        }
    }
    // Short notice (e.g. "Team 1 is full").
    if (!g_msg.empty() && now < g_msgUntil) Banner(610, 885, 1310, 935, g_msg.c_str(), 34);

    // Help bar along the bottom, as the collection's: hints on the left, button prompts on the right.
    menuovl::Rect(0, kWinY1 + 1, 1920, 1080, 0xFF101226);   // covers the collection's own help bar
    menuovl::RectV(0, 1000, 1920, 1062, 0xFF5A5898, 0xFF403E78);
    menuovl::Rect(0, 1000, 1920, 1002, 0x80B8B8F0);
    menuovl::FontText(36, 1015, g_boss ? "Start: join    Left / Right: side    Up / Down: order    LB / RB: challengers    Select: buttons    Select + Start: leave"
                                : g_clash ? "Start: join    Left / Right: seat    Up / Down: order    LB / RB: fighters    Select: buttons    Select + Start: leave"
                                : FreeSlots() ? "Start: join    Left / Right: side    Up / Down: match    Select: buttons    Select + Start: leave"
                                : "Start: join    Left / Right: team    Up / Down: order    Select: buttons    Select + Start: leave", 30, kWhite);
    float x = 1884, h = 38, gap = 12;
    auto prompt = [&](const char* key, const char* label) {
        x -= menuovl::FontWidth(label, 30);
        menuovl::FontText(x, 1015, label, 30, kWhite);
        x -= gap;
        float w = menuovl::FontWidth(key, h * 0.62f) + h * 0.55f;
        x -= w;
        KeyCap(x, 1012, key, h);
        x -= gap * 3;
    };
    char kb[40];
    _snprintf_s(kb, sizeof(kb), _TRUNCATE, "P1 on keyboard: %s", g_kb ? "On" : "Off");
    prompt("Y", kb);
    prompt("B", "Back");
    prompt("Start", "Fight");
    if (lead) {
        char who[48];
        _snprintf_s(who, sizeof(who), _TRUNCATE, "%s:", lead->kind == input::kPadKeyboard ? "1P" : lead->label.c_str());
        x -= menuovl::FontWidth(who, 30);
        menuovl::FontText(x, 1015, who, 30, 0xFFFFE08A);
    }
    menuovl::FontText(960, kWinY1 - 44, g_boss ? "Keyboard:  Enter = Fight    Esc = Back    Tab = P1 on keyboard    - / + = challengers"
                                         : g_clash ? "Keyboard:  Enter = Fight    Esc = Back    Tab = P1 on keyboard    - / + = fighters"
                                         : "Keyboard:  Enter = Fight    Esc = Back    Tab = P1 on keyboard", 28, kMuted, 1);
    menuovl::End();
}

// ---- Buttons page: one controller's own layout (future-work item 19) -----------------------------------
// Opened with Select (pressed and let go alone) on the Controllers screen or (players 3-6) while the pause menu is open, so
// players 3-6 set their own controls too. Saved per pad (input::SetOwnLayout, party.ini [buttons]).
struct ButtonsPage {
    bool open = false, fromPause = false, own = false;
    std::string key, label;
    uint32_t row[12] = {};
    int sel = 0, tab = 0;
    uint32_t prev = 0;
} g_bp;
// Rows shown: pad slot (index into the 12-slot row) and its name. Back / Start stay menu buttons.
constexpr int kBtnSlots[10] = {0, 1, 2, 3, 6, 4, 7, 5, 11, 10};
constexpr const char* kBtnNames[10] = {"X", "A", "Y", "B", "LB", "RB", "LT", "RT", "L3", "R3"};
// Left / Right order of the actions (the collection's numbers): none, singles, then combinations.
constexpr int kBtnActions = 22;   // (20, 21: the one-button Special / Hyper, e178)
constexpr uint32_t kBtnCycle[kBtnActions] = {0, 1, 4, 2, 5, 3, 6, 20, 21, 12, 16, 9, 10, 11, 13, 14, 15, 17, 18, 7, 8, 19};
constexpr uint32_t kBtnBits[20] = {0,      0x8000, 0x1000, 0x0200, 0x4000, 0x2000, 0x0800,
                                   0x9200, 0x6800, 0xC000, 0x3000, 0x0A00, 0x9000, 0x8200,
                                   0x1200, 0x5000, 0x6000, 0x4800, 0x2800, 0xD000};

std::string ActionName(uint32_t a) {
    a &= 0xFFFF;
    if (a == 20 || a == 21) return a == 20 ? "Special" : "Hyper";
    if (a == 0 || a > 21) return a ? "(other)" : "-";
    static const struct { uint32_t bit; const char* n; } kN[] = {
        {0x8000, "LP"}, {0x4000, "LK"}, {0x1000, "HP"}, {0x2000, "HK"}, {0x0200, "A1"}, {0x0800, "A2"}};
    std::string s;
    for (const auto& n : kN) if (kBtnBits[a] & n.bit) { if (!s.empty()) s += " + "; s += n.n; }
    return s;
}

uint32_t PadWordOf(const std::string& key, std::string* label, int* player) {
    input::PadInfo pads[24];
    int n = input::Pads(pads, 24), devNo = 0;
    for (int i = 0; i < n; i++) {
        if (pads[i].kind == input::kPadDevice) devNo++;
        if (key != pads[i].key) continue;
        if (label) *label = Label(pads[i], devNo);
        if (player) *player = pads[i].player;
        return pads[i].pad;
    }
    if (player) *player = -2;   // gone
    return 0;
}

void DrawButtons() {
    menuovl::Begin();
    constexpr float x0 = 470, x1 = 1450, y0 = 70, y1 = 1010;
    menuovl::Rect(0, 0, 1920, 1080, 0xC0060816);
    menuovl::RectV(x0, y0, x1, y1, 0xFF305EAE, 0xFF1E3A7E);
    Chevrons(x0, y0 + 110, x1, y1 - 10, 0x14FFFFFF);
    menuovl::Frame(x0, y0, x1, y1, 3, 0xC08FB4E8);
    menuovl::Frame(x0 - 4, y0 - 4, x1 + 4, y1 + 4, 2, 0x60D0C080);
    int player = -1;
    PadWordOf(g_bp.key, nullptr, &player);
    char title[64];
    if (player >= 0) _snprintf_s(title, sizeof(title), _TRUNCATE, "Buttons  -  %s  (%dP)", g_bp.label.c_str(), player + 1);
    else _snprintf_s(title, sizeof(title), _TRUNCATE, "Buttons  -  %s", g_bp.label.c_str());
    Banner(x0 + 24, y0 + 20, x1 - 24, y0 + 84, title, 42, kGold);
    char sub[96];
    uint32_t set[12];
    if (g_bp.own) _snprintf_s(sub, sizeof(sub), _TRUNCATE, input::PlayerLayout(player, set) ? "Set in the editor for this player" : "This controller's own buttons (kept for this pad)");
    else _snprintf_s(sub, sizeof(sub), _TRUNCATE, "Now: the game's Controller Settings, tab P%d", g_bp.tab + 1);
    menuovl::FontText(960, y0 + 96, sub, 30, kSoft, 1);
    float y = y0 + 150;
    for (int i = 0; i < 10; i++) {
        float ry1 = y + 56;
        if (i == g_bp.sel) RowSelected(x0 + 60, y, x1 - 60, ry1);
        else RowNormal(x0 + 60, y, x1 - 60, ry1);
        KeyCap(x0 + 90, y + 9, kBtnNames[i], 38);
        menuovl::FontText(x0 + 250, y + 10, ActionName(g_bp.row[kBtnSlots[i]]).c_str(), 36, kWhite);
        if (i == g_bp.sel) {
            Arrow(x0 + 225, y + 28, 26, false);
            Arrow(x1 - 90, y + 28, 26, true);
        }
        y += 64;
    }
    menuovl::FontText(960, y1 - 88, "Up / Down: button    Left / Right: change", 30, kSoft, 1);
    menuovl::FontText(960, y1 - 50, "Start: save    B: cancel    Y: use the Controller Settings tab", 30, kWhite, 1);
    menuovl::End();
}

}  // namespace

bool OpenButtons(const char* key) {
    if (!key || !key[0] || !strcmp(key, "KEYBOARD")) return false;
    int player = -1;
    std::string label;
    uint32_t w = PadWordOf(key, &label, &player);
    if (player == -2) return false;
    g_bp = ButtonsPage{};
    g_bp.open = true;
    g_bp.fromPause = !g_open;
    g_bp.key = key;
    g_bp.label = label;
    g_bp.own = input::OwnLayout(key, g_bp.row);
    if (!g_bp.own) input::LayoutFor(key, g_bp.row);
    g_bp.tab = input::LayoutTab(key);
    g_bp.prev = w;
    Se(kSeConfirm);
    Logf("buttons page: %s (%s)", label.c_str(), g_bp.fromPause ? "pause menu" : "controllers screen");
    DrawButtons();
    return true;
}

bool ButtonsOpen() { return g_bp.open; }

void ButtonsUpdate() {
    if (!g_bp.open) return;
    int player = -1;
    uint32_t w = PadWordOf(g_bp.key, nullptr, &player);
    uint32_t down = w & ~g_bp.prev;
    g_bp.prev = w;
    bool close = player == -2, esc = false;
    if (down & kUp) { g_bp.sel = (g_bp.sel + 9) % 10; Se(kSeMove); }
    if (down & kDown) { g_bp.sel = (g_bp.sel + 1) % 10; Se(kSeMove); }
    if (down & (kLeft | kRight)) {
        uint32_t& a = g_bp.row[kBtnSlots[g_bp.sel]];
        int i = 0;
        for (int k = 0; k < kBtnActions; k++) if (kBtnCycle[k] == (a & 0xFFFF)) i = k;
        i = (i + ((down & kRight) ? 1 : kBtnActions - 1)) % kBtnActions;
        a = kBtnCycle[i];
        g_bp.own = true;
        Se(kSeMove);
    }
    if (down & kStart) {
        if (g_bp.own) input::SetOwnLayout(g_bp.key.c_str(), g_bp.row);
        Se(kSeConfirm);
        close = true;
    } else if (down & kB) {
        Se(kSeBack);
        close = esc = true;
    } else if (down & kY) {
        input::SetOwnLayout(g_bp.key.c_str(), nullptr);
        Se(kSeConfirm);
        close = true;
    }
    if (close) {
        Logf("buttons page: closed (%s)", esc ? "cancelled" : player == -2 ? "controller gone" : "saved");
        g_bp.open = false;
        if (g_bp.fromPause) menuovl::Hide();
        return;
    }
    DrawButtons();
}

// Pause menu (selgame's hook, every frame it's open): Select pressed and let go alone on the controller of a
// player 3-6 opens its Buttons page (not 1 / 2, who pause with that button; TheSplitScreenGuy 2026-12-27); after the page closes, the menu waits until that pad's buttons are all let go (so the
// Start / B that closed the page doesn't also act on the menu). true = the menu must not run this frame.
std::string g_queued;   // OpenButtonsInPause: opened by the next pause-menu frame
void OpenButtonsInPause(const char* key) { g_queued = key ? key : ""; }

bool PauseButtonsWatch() {
    static std::vector<std::pair<std::string, std::pair<uint32_t, bool>>> st;   // key -> (last word, Select armed)
    static std::string holdKey;
    static DWORD seenAt = 0;
    const DWORD now = GetTickCount();
    if (now - seenAt > 200) st.clear();   // the menu just opened: a button still held from pausing isn't a new press
    seenAt = now;
    if (g_bp.open) { holdKey = g_bp.key; return true; }
    input::PadInfo pads[24];
    int n = input::Pads(pads, 24);
    if (!g_queued.empty()) {   // a player 3-6 paused with Start: straight to their page
        std::string k; k.swap(g_queued);
        if (OpenButtons(k.c_str())) return true;
    }
    if (!holdKey.empty()) {
        bool held = false;
        for (int i = 0; i < n; i++) if (holdKey == pads[i].key && (pads[i].pad & 0xFF0F)) held = true;
        if (held) return true;
        holdKey.clear();
    }
    for (int i = 0; i < n; i++) {
        const input::PadInfo& p = pads[i];
        if (p.kind == input::kPadKeyboard || p.player < 2) continue;
        auto it = std::find_if(st.begin(), st.end(), [&](const auto& s) { return s.first == p.key; });
        if (it == st.end()) { st.push_back({p.key, {p.pad, false}}); continue; }
        uint32_t prev = it->second.first, down = p.pad & ~prev;
        bool& armed = it->second.second;
        it->second.first = p.pad;
        if ((down & kBack) && !(p.pad & ~kBack & 0xFFFF)) armed = true;
        else if (down & ~kBack) armed = false;
        if (armed && (prev & kBack) && !(p.pad & kBack)) {
            armed = false;
            if (OpenButtons(p.key)) return true;
        }
    }
    return false;
}

void SetLog(void (*log)(const char*)) { g_log = log; }

void Open(int team1, int team2, bool simul, bool training, bool clash, bool teamPlay, bool arcade, bool brawl, bool boss) {
    g_clash = clash;
    g_boss = boss && clash;
    g_teamPlay = teamPlay;
    g_arcade = arcade;
    g_arcBrawl = brawl;
    g_size[1] = std::clamp(team1, 1, 3);
    g_size[2] = arcade ? 0 : std::clamp(team2, 1, 3);
    g_simul = simul;
    g_training = training;
    const bool free = FreeSlots();
    std::vector<std::string> joined;   // on the screen before a change to / from a tournament: nobody has to press Start again
    const Seats* from = nullptr;       // where the seats come from instead of the saved ones
    if (free != g_wasFree) {
        if (g_keep) for (const auto& e : g_e) joined.push_back(e.key);
        g_keep = false;
        if (free && !g_usual.ok) {   // (still there: no normal seats were confirmed since the last tournament, the ones in force are its own)
            g_usual = Seats{true, input::KeyboardP1(), {}};
            for (const auto& e : input::SavedSeats()) g_usual.pads.push_back({e.first, e.second});   // (the ones that are off too)
        }
        g_wasFree = free;
    }
    if (free && g_tour.ok) from = &g_tour;
    else if (!free && g_usual.ok) from = &g_usual;
    if (g_keep) {
        // Back from this screen to the settings and in again: keep the arrangement (team sizes may
        // have changed: whoever no longer fits goes to the middle).
        g_keep = false;
        for (int t = 1; t <= 2; t++) {
            auto v = Team(t);
            for (int i = Cap(t); i < (int)v.size(); i++) if (v[i]->kind != input::kPadKeyboard) v[i]->team = 0;
            Renumber(t);
        }
        Renumber(0);
        g_kEnter = g_kEsc = g_kTab = true;
        g_open = true;
        g_msg.clear();
        Logf("controllers screen reopened (%d vs %d%s)", g_size[1], g_size[2], simul ? ", simultaneous" : "");
        Draw();
        return;
    }
    g_e.clear();
    g_waitPrev.clear();
    g_kb = from ? from->kb : input::KeyboardP1();
    // Remembered controllers come back where they were; the rest wait for Start. Test pads always show.
    input::PadInfo pads[24];
    int n = input::Pads(pads, 24);
    std::vector<std::pair<Entry, int>> placed;
    int devNo = 0;
    for (int i = 0; i < n; i++) {
        const input::PadInfo& p = pads[i];
        if (p.kind == input::kPadDevice) devNo++;
        if (p.kind == input::kPadKeyboard) continue;
        int seat = -1;
        bool known = p.kind == input::kPadTest || input::SavedSeat(p.key, &seat);
        if (p.kind == input::kPadTest) seat = p.player;
        else if (from) {
            int s = -1;
            const bool in = SeatIn(*from, p.key, &s);
            if (in) seat = s;
            else if (!free || !known) seat = -1;   // (new since: on the screen, not playing)
            known = known || in || std::find(joined.begin(), joined.end(), p.key) != joined.end();
        } else if (std::find(joined.begin(), joined.end(), p.key) != joined.end()) known = true;
        if (!known) { g_waitPrev.push_back({p.key, p.pad}); continue; }
        Entry e;
        e.key = p.key;
        e.name = p.name;
        e.kind = p.kind;
        e.label = Label(p, devNo);
        e.prev = e.now = p.pad;
        g_e.push_back(e);
        Place(g_e.back(), seat);
    }
    for (int t = 0; t < 3; t++) Renumber(t);
    if (g_kb) SetKeyboard(true);
    g_kEnter = g_kEsc = g_kTab = true;   // keys still held from the settings list don't count
    g_open = true;
    g_msg.clear();
    Logf("controllers screen opened (%d vs %d%s%s%s), %d controllers listed", g_size[1], g_size[2], simul ? ", simultaneous" : "",
         boss ? ", boss clash" : clash ? ", hero clash" : "", arcade ? ", arcade" : "",
         (int)g_e.size());
    Draw();
}

int Update() {
    if (!g_open) return 0;
    Sync();
    if (g_bp.open) { ButtonsUpdate(); return 0; }
    // Select pressed and let go on its own: that controller's Buttons page (Select + Start still leaves).
    for (auto& e : g_e) {
        if (e.kind == input::kPadKeyboard) continue;   // (test pads too: test runs)
        uint32_t down = e.now & ~e.prev;
        if ((down & kBack) && !(e.now & ~kBack & 0xFFFF)) e.backArm = true;
        else if (down & ~kBack) e.backArm = false;
        if (e.backArm && (e.prev & kBack) && !(e.now & kBack)) {
            e.backArm = false;
            if (OpenButtons(e.key.c_str())) return 0;
        }
    }
    int result = 0;
    bool toggleKb = false;
    Entry* lead = Leader();
    std::string leadKey = lead ? lead->key : "";
    // Snapshot of edges first: moving entries reorders the vector.
    struct Act { std::string key; uint32_t down, now; };
    std::vector<Act> acts;
    for (auto& e : g_e) {
        if (e.kind == input::kPadKeyboard) continue;
        uint32_t down = e.now & ~e.prev;
        if (down) acts.push_back({e.key, down, e.now});
    }
    for (const auto& a : acts) {
        Entry* e = nullptr;
        for (auto& x : g_e) if (x.key == a.key) e = &x;
        if (!e) continue;
        bool isLead = a.key == leadKey || (leadKey.empty() && e->team == 0);
        if ((a.down & kStart) && (a.now & kBack)) {          // Select + Start: leave
            Logf("controllers screen: %s left", e->label.c_str());
            Se(kSeBack);
            int t = e->team;
            g_e.erase(std::find_if(g_e.begin(), g_e.end(), [&](const Entry& x) { return x.key == a.key; }));
            Renumber(t);
            g_waitPrev.push_back({a.key, a.now});
            continue;
        }
        g_lastActive = a.key;   // all-CPU Hero Clash: the controller used last directs
        if (a.down & kStart) {
            if (isLead) result = 1;
            continue;
        }
        if ((a.down & kY) && isLead) { toggleKb = true; continue; }
        if (g_clash && isLead && (a.down & (kLB | kRB))) {   // Hero Clash: fewer / more fighters (Boss Clash: challengers)
            int n = selgame::ClashFighters() + ((a.down & kRB) ? 1 : -1);
            if (n >= 2 && n <= 6) { SetFighters(n); Se(kSeMove); }
            continue;
        }
        if (a.down & kB) {
            if (isLead && e->team != 0) { result = -1; continue; }
            if (isLead && leadKey.empty()) { result = -1; continue; }
            if (e->team != 0) { MoveTo(*e, 0); Se(kSeBack); }
            continue;
        }
        if (a.down & (kLeft | kRight)) {
            bool left = (a.down & kLeft) != 0;
            int target = e->team == 0 ? (left ? 1 : 2) : ((e->team == 1) != left ? 0 : e->team);
            if (target == e->team) continue;
            if (target != 0 && (int)Team(target).size() >= Cap(target)) {
                Say(g_boss && target == 2 ? "There is only one boss" : g_clash || FreeSlots() ? "No free seat on that side" : target == 1 ? "Team 1 is full"
                    : g_arcade ? "Team 2 is the arcade's CPU" : "Team 2 is full");
                continue;
            }
            MoveTo(*e, target);
            Se(target == 0 ? kSeBack : kSeConfirm);   // onto a team: confirm; to Not Playing: the softer back
            continue;
        }
        if ((a.down & (kUp | kDown)) && e->team != 0) {
            if (FreeSlots()) {   // to the row above / below: an empty slot, or trade with whoever is there
                const int to = e->order + ((a.down & kUp) ? -1 : 1);
                if (to < 0 || to > 2) continue;
                Entry* other = nullptr;
                for (Entry* o : Team(e->team)) if (o->order == to) other = o;
                if (other && other->kind == input::kPadKeyboard) continue;
                if (other) other->order = e->order;
                e->order = to;
                Se(kSeMove);
                continue;
            }
            auto v = Team(e->team);
            int i = (int)(std::find(v.begin(), v.end(), e) - v.begin());
            int j = i + ((a.down & kUp) ? -1 : 1);
            if (j < 0 || j >= (int)v.size() || v[j]->kind == input::kPadKeyboard) continue;
            std::swap(v[i]->order, v[j]->order);
            Se(kSeMove);
        }
    }
    // Keyboard: Enter / F1 = fight, Esc / Backspace = back, Tab = P1 on keyboard.
    bool enter = Key(VK_RETURN) || Key(VK_F1), esc = Key(VK_ESCAPE) || Key(VK_BACK), tab = Key(VK_TAB);
    bool minus = Key(VK_OEM_MINUS) || Key(VK_SUBTRACT), plus = Key(VK_OEM_PLUS) || Key(VK_ADD);
    if (g_clash && ((minus && !g_kMinus) || (plus && !g_kPlus))) {
        int n = selgame::ClashFighters() + (plus && !g_kPlus ? 1 : -1);
        if (n >= 2 && n <= 6) { SetFighters(n); Se(kSeMove); }
    }
    g_kMinus = minus; g_kPlus = plus;
    if (enter && !g_kEnter) result = 1;
    if (esc && !g_kEsc) result = -1;
    if (tab && !g_kTab) toggleKb = true;
    g_kEnter = enter; g_kEsc = esc; g_kTab = tab;
    if (toggleKb) {
        SetKeyboard(!g_kb);
        Se(kSeConfirm);
        Logf("controllers screen: P1 on keyboard %s", g_kb ? "on" : "off");
    }

    if (result == 1 && g_arcade && Team(1).empty()) {   // Arcade needs a player on Team 1
        Say("Move a controller onto Team 1 first");
        Se(kSeBack);
        result = 0;
    }
    if (result == 1) {
        std::vector<Entry*> all;
        for (auto& e : g_e) all.push_back(&e);
        char (*keys)[48] = new char[all.size() + 1][48];
        std::vector<int> players;
        int n = 0;
        for (int t = 0; t < 3; t++) {
            auto v = Team(t);
            for (int i = 0; i < (int)v.size(); i++) {
                strncpy_s(keys[n], v[i]->key.c_str(), _TRUNCATE);
                players.push_back(t == 0 ? -1 : Player(t, FreeSlots() ? v[i]->order : i));
                n++;
            }
        }
        const bool free = FreeSlots();
        input::ApplyAssignment(keys, players.data(), n, g_kb, !free);
        if (free) {
            g_tour = Seats{true, g_kb, {}};
            for (int i = 0; i < n; i++) g_tour.pads.push_back({keys[i], players[i]});
        } else g_usual.ok = false;   // the saved seats are the usual ones again
        delete[] keys;
        // All-CPU Hero Clash (TheSplitScreenGuy 2026-11-24, for showcase videos): nobody on a seat -> the first controller
        // on Not Playing still picks the characters (as player 1) but doesn't play; every fighter is a bot.
        // The director = the controller used last on this screen (the one that pressed Start, or with Enter on the
        // keyboard the pad moved / pressed last), else the first one on Not Playing.
        std::string director;
        // Also all-CPU Simultaneous (TheSplitScreenGuy 2026-11-25): the director picks in screen 1 (stage / music too).
        if ((g_clash || g_simul) && !g_kb && Team(1).empty() && Team(2).empty()) {
            for (Entry* e : Team(0)) if (e->kind != input::kPadKeyboard && e->key == g_lastActive) director = e->key;
            if (director.empty())
                for (Entry* e : Team(0)) if (e->kind != input::kPadKeyboard) { director = e->key; break; }
        }
        input::SetDirector(director.empty() ? nullptr : director.c_str());
        Close();
        return 1;
    }
    if (result == -1) {
        Logf("controllers screen: back to settings");
        Close();
        g_keep = true;
        return -1;
    }
    Draw();
    return 0;
}

void Close() {
    g_open = false;
    menuovl::Hide();
}

bool IsOpen() { return g_open; }

void Forget() { g_keep = false; }

}  // namespace assign
