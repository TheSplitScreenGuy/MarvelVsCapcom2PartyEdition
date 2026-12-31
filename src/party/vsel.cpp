#include "vsel.h"
#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include "game.h"
#include "input.h"
#include "skins.h"
#include "selgame.h"
#include "sndrep.h"
#include "presets.h"
#include "sprdata.h"
#include "artrep.h"
#include "stages.h"
#include "music.h"
#include "customstage.h"
#include "simul.h"
#include "drset.h"
#include <algorithm>
#include <string>

namespace vsel {
namespace {

constexpr uint32_t kAttack = game::kLP | game::kHP | game::kLK | game::kHK;
constexpr uint32_t kBack = game::kA1 | game::kA2;
constexpr int kSkinPage = 7;   // left / right in the skin list jump this many rows (= rows shown)
constexpr uint32_t kDirs = game::kUp | game::kDown | game::kLeft | game::kRight;

// One cursor per team slot, indexed by the slot's owner (player side + 2*slot).
struct VCursor {
    bool active = false;     // someone controls this slot
    int picker = -1;         // controlling player
    int x = 0, y = 0;
    State state = State::Browse;
    int menu = 0;
    int lockId = -1, lockAssist = 0;
    bool assistDone = false;
    bool fed = false;
    int colorSet = 0;
    bool colorLocked = false;
    int feedId = -1;         // character the feeder enters for this slot (placeholder for a duplicate; -1 = lockId)
    bool bot = false;        // a CPU fighter whose picks the mod makes at random (BotSlot)
    int botTimer = 0;        // frames since the bot started choosing
    bool rndSkin = false;    // the skin list is on its RANDOM row
    bool fromPreset = false; // locked by a 1-hero / whole line-up preset: assist + skin entered by the mod
    int cycleId = -1;        // on the "?" box: the character its preview shows now (cycles; not the pick)
    int cycleTimer = 0;
};

struct PlayerIn {            // per physical player: edge detection + auto-repeat
    uint32_t prev = 0;
    int holdFrames = 0;
    int stickFrames = 0;     // right stick held (skin list fast scroll)
    uint32_t prevRaw = 0;    // raw pad word (presets panel buttons LB / A / B / Y)
    uint32_t rawDown = 0;    // raw buttons pressed this step
};

struct Team {
    Phase phase = Phase::None;
    int turn = -1;           // slot whose assist turn it is (Assist phase)
    // Presets panel (PanelView)
    bool panelOpen = false;
    int panelSel = 0;
    int panelTab = -1;       // Hero Clash: which preset size the panel lists (Tabs; -1 = the team's own size)
    float slide = 0.f;
    bool loaded = false;     // picks loaded from a preset: assist turns / colours are entered by the mod
    int saveMsg = 0, saveTimer = 0;
    bool speedWait = false;  // ready, but the other team's game speed menu comes first
};

// Feeder state (drives one side's real cursor; see Feed below).
enum class F { Idle, Position, Settle, OpenMenu, PlayerMenu, Held, WaitMenu, Adjust, AdjustWait, Confirm, WaitCommit };

struct Feeder {
    F st = F::Idle;
    int timer = 0, tries = 0;
    int pick = -1, player = -1;
    uint32_t dir = 0;   // direction held during AdjustWait
    bool holdWanted = false;   // last pick: confirm pressed (before the menu was ready); hold once it is
    int rounds = 0;   // how often the target was given up and tried anew
};

// All select state, one per Simultaneous match (SetInstance); the usual names below refer to the current
// instance, so the logic is unchanged. Instance 0 = the normal single select.
struct VState {
    VCursor v[6];
    PlayerIn in[6];
    Team team[2];
    bool wasInSelect = false;
    int size[2] = {3, 3};
    bool autoAssist = false;
    Feeder f[2];
    uint32_t stepNo = 0, lastFeed[2] = {0, 0};
    bool preset = false;   // picks were preset (follow-up match): players' input is ignored
    bool splitPreset = false;   // ... from ReplaySplit (Simultaneous rematch): this cell's own picks, the select is skipped
    bool skipWait = false, fixPicks = false;   // ... its skip / its picks at the versus start are still to come
    int skipFrames = 0, replaySpeed = -1;
    bool dupFix = false;   // a slot was entered as a placeholder: write the real picks at the versus start
    // Stage selector (StageView)
    struct {
        bool open = false, chosen = false, waiting = false;
        int sel = 0, frames = 0, mover = -1;
        int tab = 0, csel = 0;   // MVC2 / CUSTOM tab, the CUSTOM tab's cursor
        // MVC2 tab: custom stages with "tabs": ["MVC2"] come after the game's own (TheSplitScreenGuy 2026-12-10); msel = the cursor
        // on one of them (index into TabStages(0)), -1 = on the game's grid (sel); mpend = the remembered one may
        // still arrive (the list is read in the background)
        int msel = -1; bool mpend = false;
        int fsel = -1, fmsel = -1;   // FAVORITES tab's own cursor (as sel / msel; -1 = its first stage)
        // floor panel (TheSplitScreenGuy 2026-12-21): a floor-break stage picked -> choose the floor the match starts on (not remembered):
        // fpN floors (> 1 = open) of TabStages(fpTab)[fpIdx], fpSel the cursor (0 = floor 1)
        int fpN = 0, fpSel = 0, fpTab = 0, fpIdx = 0, fpFrames = 0;
        uint32_t prev[6] = {};
        int hold[6] = {};
    } stage;
    // Music selector (MusicView; opens after the stage is chosen, music.h)
    struct {
        bool open = false, chosen = false;
        int sel = 0, frames = 0, mover = -1;
        int tab = 0;             // music::Track::game shown (LB / RB; 2026-12-09)
        uint32_t prev[6] = {};
        int hold[6] = {};
        bool dr = false;         // Danger Room screens (DrUpdate)
        int drPage = 0, drSub = -1, drSel = 0, drMainSel[2] = {0, 0};
    } music;
    struct {   // Boss Clash: the boss screen (BossUpdate; before the stage selector)
        bool open = false, chosen = false, list = false;
        int sel = 0, lsel = 0, frames = 0, mover = -1;
        uint32_t prev[6] = {};
        int hold[6] = {};
        const char* msg = nullptr;
        int msgTo = 0;
    } boss;
    int allMsg = 0, allTimer = 0;   // Hero Clash whole line-up save (RB): 1 saved, 2 already saved, 3 failed
    // Nobody had a controller when this select started (an all-CPU game / a Simultaneous cell nobody plays):
    // CPU picks, stage and music go by themselves. Decided once, so a pad dropping out for a moment mid-select
    // doesn't hand the select to the CPU.
    bool nobody = false;
    bool speedDone = false;   // "Free Select": this select's game speed menu has been answered
    int forceStage = -1;       // stage id written into S+0x6D04 until the match loader ran (-1 = none)
    uint32_t forceSince = 0;   // GetTickCount when forcing started (safety timeout)
    // Live hero-card portraits (LiveCards): per record, the character last copied into its card by the mod
    // (-1 none) and the game's own "copied last" value at that time.
    int cardShown[6] = {-1, -1, -1, -1, -1, -1};
    int cardGame[6] = {-1, -1, -1, -1, -1, -1};
    int bannerBoss[2] = {-1, -1};   // the side's name banner should read "ABYSS n" (no game art for it): the Abyss id
};
VState g_states[kInstances];
VState* g_s = &g_states[0];
int g_sizeOverride = 0;   // Simultaneous select split: picks per player (team size), 0 = Versus Settings
bool g_presetPending = false;
int g_presetSize[2] = {1, 1};
PresetPick g_presetPick[2][3] = {};
// Simultaneous rematch: each cell's last picks (kept) and the ones the next split enters again (ReplaySplit).
struct SplitPicks { bool ok = false; int size = 0; PresetPick pick[2][3] = {}; int assist[2][3] = {}; int speed = -1; };
SplitPicks g_splitLast[kInstances], g_splitNext[kInstances], g_splitRound[kInstances];   // (g_splitRound: a tournament's round 1)
bool g_partyActive = false;   // SetPartyActive
int g_stageMem[2] = {0, -1};   // stage selector index remembered for Versus / Training (-1 = the Training stage, -2 = a custom stage under MVC2)
int g_lastStage = -1;          // stage id of the last party match that had a chosen stage (same-characters rematch)
// The music selector row last picked (TheSplitScreenGuy 2026-12-13: after Samurai Shrine, Danger Room / Mutant Hunting opened
// with the Shrine's song highlighted - STAGE DEFAULT on a custom stage is stored in music::Choose as that stage's
// track, so the cursor followed the track. The row is remembered here instead: STAGE DEFAULT stays STAGE DEFAULT.)
int g_musicRow = music::kDefault;
int g_musicTab = 0;            // the music selector tab of that choice (FAVORITES reopens on FAVORITES)
int g_stageTab[2] = {0, 0};    // the stage tab (music game id: 0 MVC2 .. 7 CUSTOM) remembered for Versus / Training
bool g_testTabPending = false; // testCustom: move to a tab that shows that stage once the list has arrived
std::string g_customMem[2];    // the CUSTOM tab's last stage id for Versus / Training
#define g_v (g_s->v)
#define g_in (g_s->in)
#define g_team (g_s->team)
#define g_wasInSelect (g_s->wasInSelect)
#define g_size (g_s->size)
#define g_autoAssist (g_s->autoAssist)
#define g_f (g_s->f)
#define g_stepNo (g_s->stepNo)
#define g_lastFeed (g_s->lastFeed)

constexpr int kStart[6][2] = {{3, 3}, {4, 3}, {3, 4}, {4, 4}, {3, 5}, {4, 5}};  // Ruby, Cable, Hayato, Cap, BB Hood, Doom
void (*g_log)(const char*) = nullptr;

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}

template <typename T> T* Ptr(uintptr_t a) { return reinterpret_cast<T*>(a); }

uintptr_t State_() {
    __try { return *Ptr<uintptr_t>(game::kStatePtr); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

uintptr_t Record(int side, int pick) {
    uintptr_t st = State_();
    return st ? st + game::kCharRecBase + (side + pick * 2) * game::kSideBlockStride : 0;
}

int CellId(int x, int y) {
    if (x < 0 || y < 0 || x >= game::kGridW || y >= game::kGridH) return -1;
    for (const auto& b : kBossCells) if (b[0] == x && b[1] == y) return b[2];
    return game::kGrid[y][x];
}

// "?" random box (TheSplitScreenGuy 2026-11-25): the empty top-left corner of the grid. Locking it picks a random
// character; the player still chooses the assist and the skin.
bool RandomCell(int x, int y) { return x == kRandomX && y == kRandomY; }
bool Selectable(int x, int y) { return CellId(x, y) >= 0 || RandomCell(x, y); }

uint32_t Rand() {
    static uint32_t seed = GetTickCount() * 2654435761u ^ 0x9E3779B9u;
    seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
    return seed;
}
// Any character on the grid, all equally likely.
int RandomChar(int* cx = nullptr, int* cy = nullptr) {
    int n = 0, xs[64], ys[64];
    for (int y = 0; y < game::kGridH; y++)
        for (int x = 0; x < game::kGridW; x++)
            if (CellId(x, y) >= 0 && !IsBoss(CellId(x, y)) && n < 64) { xs[n] = x; ys[n] = y; n++; }
    if (!n) return 0;
    int i = int(Rand() % uint32_t(n));
    if (cx) *cx = xs[i];
    if (cy) *cy = ys[i];
    return CellId(xs[i], ys[i]);
}

int DefaultAssist(int charId) {
    __try { return *Ptr<uint8_t>(game::kDefaultAssistTable + charId) % 3; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// Abyss forms in teams (TheSplitScreenGuy 2026-12-14): briefly solo-only, then the TheSplitScreenGuy chose "both, by setting" - teams of
// Abyss forms play boss-style (the next form comes in on a K.O., no tags) by default, normal tagging as a later
// option. So every side may pick them; this hook stays for that setting.
// Party Edition Versus / Training only (TheSplitScreenGuy 2026-12-14: arcade Abyss stays as it is) - in Arcade the cells are off.
bool BossOk(int side) { return (side == 0 || side == 1) && (selgame::VersusMode() >= 0 || selgame::TrainingLaunch()); }
bool SelectableFor(int side, int x, int y) { return Selectable(x, y) && (!IsBoss(CellId(x, y)) || BossOk(side)); }

// Move one step in a direction, skipping empty cells (and Abyss cells where they can't be picked); stays put at the edge.
void Step(VCursor& v, int dx, int dy, int side) {
    int x = v.x, y = v.y;
    for (int i = 0; i < game::kGridW; i++) {
        x += dx; y += dy;
        if (x < 0 || y < 0 || x >= game::kGridW || y >= game::kGridH) return;
        if (SelectableFor(side, x, y)) { v.x = x; v.y = y; return; }
    }
}

void Reset() {
    for (int p = 0; p < 6; p++) {
        g_v[p] = VCursor{};
        g_v[p].x = kStart[p][0];
        g_v[p].y = kStart[p][1];
        g_in[p].prev = input::Connected(p) ? input::Word(p) : 0;  // ignore buttons held on entry
        g_in[p].holdFrames = 0;
        g_in[p].prevRaw = input::Connected(p) ? input::Pad(p) : 0;
        g_in[p].rawDown = 0;
    }
    g_team[0] = g_team[1] = Team{};
}

int Owner(int side, int slot) { return side + slot * 2; }

// Team size for the Versus sub-mode (1 vs 1 etc.); 3 for everything else. Slots >= size are fillers: MvC2
// always takes three picks, so the mod locks a hidden placeholder character for them and enters it itself
// (no cursor, no assist turn, no colour); in the match they start KO'd (party.cpp KillFillers).
bool Filler(int side, int slot) { return slot >= g_size[side]; }
// Match Type "Player Assists": teammates pick the assist type with the button they call it with, so the
// assist turns at select are confirmed by the mod (menu hidden, sounds muted).
bool AutoAssist(int side, int slot) { return g_autoAssist || Filler(side, slot) || g_size[side] == 1; }

bool CellOf(int id, int* x, int* y) {
    for (int yy = 0; yy < game::kGridH; yy++)
        for (int xx = 0; xx < game::kGridW; xx++)
            if (CellId(xx, yy) == id) { *x = xx; *y = yy; return true; }
    return false;
}

// Give each filler slot a character no other slot on the team has (MvC2 refuses duplicates), with its
// default assist and the first colour, already locked.
void AssignFillers(int side) {
    for (int s = 0; s < 3; s++) {
        if (!Filler(side, s)) continue;
        VCursor& v = g_v[Owner(side, s)];
        for (int id = 0; id <= 0x3A; id++) {
            int x, y;
            if (IsBoss(id) || !CellOf(id, &x, &y)) continue;
            bool used = false;
            for (int o = 0; o < 3; o++) {
                const VCursor& w = g_v[Owner(side, o)];
                if (o != s && w.state != State::Browse && w.lockId == id) used = true;
            }
            if (used) continue;
            v.lockId = id; v.x = x; v.y = y;
            break;
        }
        v.state = State::Locked;
        v.menu = v.lockAssist = DefaultAssist(v.lockId);
        v.colorSet = 0; v.colorLocked = true;
        Logf("select: side %d slot %d is a filler (char 0x%02X, starts KO'd)", side + 1, s + 1, v.lockId);
    }
}

// Same character more than once on a team (TheSplitScreenGuy 2026-11-24: any number of the same character in a match).
// MvC2's select refuses to confirm a character the team already has, so a slot whose character an earlier
// slot of the team already has is entered as a placeholder (a character nobody on the team has); right after
// that slot is committed its record's +0x6C0 gets the real character, and all picks are written once more
// when the versus game starts (TryFixPicks, as for a skipped select), before the fighters are loaded.
int FeedId(const VCursor& v) { return v.feedId >= 0 ? v.feedId : v.lockId; }
// Party Edition Arcade: no Abyss form on the player team. Manual picks are refused at the lock (ArcadeRefuses); what
// still gets here (a preset) becomes a random character the team doesn't have.
// The same character more than once IS allowed (TheSplitScreenGuy 2026-12-19, session arcade-hero-count). The first test's crash
// (a team of one character three times, AV 140611EB5 at the arcade's match load) came from TryFixPicks writing BOTH
// sides' picks at 02-01-02-00: in Arcade side 2 is the arcade's CPU team, which the mod's cursors never pick, so its
// records got junk characters. WritePicks now leaves side 2 alone in Arcade.
bool ArcadeRefuses(int side, int slot, int id) {
    (void)slot;
    if (side != 0 || !selgame::ArcadeLaunch()) return false;
    return IsBoss(id);
}
void ArcadeNoDuplicates(int side) {   // (name kept: now it only replaces Abyss forms)
    if (side != 0 || !selgame::ArcadeLaunch()) return;
    bool used[0x40] = {};
    for (int s = 0; s < 3; s++) { const int id = g_v[Owner(side, s)].lockId; if (id >= 0 && id < 0x40) used[id] = true; }
    for (int s = 0; s < 3; s++) {
        VCursor& v = g_v[Owner(side, s)];
        if (v.lockId < 0 || v.lockId >= 0x40 || !IsBoss(v.lockId)) continue;
        const int was = v.lockId, start = int(GetTickCount() % 0x3B);
        for (int k = 0; k <= 0x3A; k++) {
            const int id = (start + k) % 0x3B;
            int x, y;
            if (IsBoss(id) || used[id] || !CellOf(id, &x, &y)) continue;
            v.lockId = id;
            break;
        }
        used[v.lockId] = true;
        Logf("select: arcade: side %d slot %d had char 0x%02X (Abyss form) -> 0x%02X instead", side + 1, s + 1, was, v.lockId);
    }
}
// Arcade duplicates (TheSplitScreenGuy 2026-12-19): teammates with the same character never share a colour, so they can be told
// apart. ArcadeColorTaken: another slot of the team with the same character has colour set `set` (locked, or - for
// a slot still choosing - an earlier slot). ArcadeSpreadColors: at the start of the colour turn (and for colours that
// come locked: presets, fillers) a clash moves the later slot to the first free set of that character.
bool ArcadeColorTaken(int side, int slot, int set) {
    if (side != 0 || !selgame::ArcadeLaunch()) return false;
    const VCursor& v = g_v[Owner(side, slot)];
    for (int s = 0; s < 3; s++) {
        if (s == slot || Filler(side, s)) continue;
        const VCursor& w = g_v[Owner(side, s)];
        if (w.lockId == v.lockId && w.colorSet == set && (w.colorLocked || s < slot)) return true;
    }
    return false;
}
void ArcadeSpreadColors(int side) {
    if (side != 0 || !selgame::ArcadeLaunch()) return;
    for (int s = 1; s < 3; s++) {
        VCursor& v = g_v[Owner(side, s)];
        if (Filler(side, s) || v.lockId < 0) continue;
        bool clash = false;
        for (int o = 0; o < s; o++) clash |= !Filler(side, o) && g_v[Owner(side, o)].lockId == v.lockId && g_v[Owner(side, o)].colorSet == v.colorSet;
        if (!clash) continue;
        const int total = skins::kBuiltIn + skins::Count(v.lockId), was = v.colorSet;
        for (int k = 1; k < total; k++) {
            const int c = (was + k) % total;
            bool used = false;
            for (int o = 0; o < 3; o++) used |= o != s && !Filler(side, o) && g_v[Owner(side, o)].lockId == v.lockId && g_v[Owner(side, o)].colorSet == c;
            if (!used) { v.colorSet = c; break; }
        }
        Logf("select: arcade: side %d slot %d has char 0x%02X like a teammate -> colour %d (was %d)", side + 1, s + 1, v.lockId,
             v.colorSet, was);
    }
}
bool g_arcDup = false;   // this select's player team has a character twice (Arcade only; ArcadeRepicks)
void ComputeFeedIds(int side) {
    ArcadeNoDuplicates(side);
    bool used[0x40] = {};
    for (int s = 0; s < 3; s++) { int id = g_v[Owner(side, s)].lockId; if (id >= 0 && id < 0x40) used[id] = true; }
    bool fed[0x40] = {};
    for (int s = 0; s < 3; s++) {
        VCursor& v = g_v[Owner(side, s)];
        v.feedId = -1;
        if (v.lockId < 0 || v.lockId >= 0x40) continue;
        if (!fed[v.lockId] && !IsBoss(v.lockId)) { fed[v.lockId] = true; continue; }   // Abyss: always a placeholder
        for (int id = 0; id <= 0x3A; id++) {
            int x, y;
            if (IsBoss(id) || used[id] || fed[id] || !CellOf(id, &x, &y)) continue;
            v.feedId = id;
            fed[id] = true;
            break;
        }
        g_s->dupFix = true;
        if (side == 0 && selgame::ArcadeLaunch()) g_arcDup = true;   // (ArcadeRepicks: every later arcade match too)
        Logf("select: side %d slot %d has char 0x%02X %s -> entered as 0x%02X, real id written after",
             side + 1, s + 1, v.lockId, IsBoss(v.lockId) ? "(Abyss form)" : "twice on the team", v.feedId);
    }
}

// Who controls each slot: its owner, or (no controller) the first connected teammate in slot order. A team
// with nobody connected is run by the other team's first player once their own team has been entered
// (Training / single player: the game then moves on to the other team's selection, the same order).
bool HumanOn(int side) {
    for (int s = 0; s < 3; s++) if (input::Connected(Owner(side, s))) return true;
    return false;
}
// CPU fighters (TheSplitScreenGuy 2026-11-25, Versus Settings "CPU Opponents"): a slot the game's CPU will fight with -
// in Hero Clash a seat without a controller, elsewhere a team nobody of its own plays (a Simultaneous cell
// side: the cell's player of that side has no pad) - gets its picks at random when the setting is Random,
// or when nobody in this select can pick it (a Simultaneous cell without players: nobody sees that screen).
// Party Versus / Training launches only (not Arcade, not preset selects).
bool BotSlot(int side, int s) {
    if (!g_partyActive || g_s->preset || Filler(side, s) || selgame::VersusMode() < 0) return false;
    const bool cpu = selgame::HeroClash() ? !input::Connected(Owner(side, s)) : !HumanOn(side);
    if (!cpu) return false;
    return selgame::CpuRandom() || g_s->nobody;
}
bool AllBots(int side) {
    bool any = false;
    for (int s = 0; s < 3; s++) {
        if (Filler(side, s)) continue;
        if (!g_v[Owner(side, s)].bot) return false;
        any = true;
    }
    return any;
}

// A whole line-up loaded for a team nobody plays (future-work item 12, 2026-12-10): that team's picks go in at the
// same time as the other team's, not after (party.cpp sets the collection's Opponent to Human for the select, so
// the game takes them; back to CPU for the match).
bool g_lineupBoth = false; bool SplitSelect();
void AssignPickers(int side) {
    // Party Edition Arcade (TheSplitScreenGuy 2026-12-19): Team 2 is always the arcade's CPU team - nobody takes it over.
    if (side == 1 && selgame::ArcadeLaunch()) {
        for (int s = 0; s < 3; s++) { VCursor& v = g_v[Owner(side, s)]; v.picker = -1; v.active = false; v.bot = false; }
        return;
    }
    int first = -1;
    for (int s = 0; s < 3; s++) if (input::Connected(Owner(side, s))) { first = Owner(side, s); break; }
    if (first < 0 && ((g_team[side ^ 1].phase == Phase::Done && !SpeedPending(side ^ 1)) || g_lineupBoth))
        for (int s = 0; s < 3; s++) if (input::Connected(Owner(side ^ 1, s))) { first = Owner(side ^ 1, s); break; }
    for (int s = 0; s < 3; s++) {
        VCursor& v = g_v[Owner(side, s)];
        if (Filler(side, s)) { v.picker = -1; v.active = false; v.bot = false; continue; }
        if (BotSlot(side, s)) {
            if (!v.bot) {
                v.bot = true;
                v.botTimer = 0;
                Logf("select: side %d slot %d is a CPU fighter with random picks", side + 1, s + 1);
            }
            v.picker = -1;
            v.active = true;
            continue;
        }
        v.bot = false;
        int picker = input::Connected(Owner(side, s)) ? Owner(side, s) : first;
        if (picker != v.picker && picker >= 0 && v.state == State::Browse) {
            if (picker == Owner(side, s)) {
                // The owner (re)joins: their cursor starts on their own start character.
                v.x = kStart[Owner(side, s)][0]; v.y = kStart[Owner(side, s)][1];
            } else {
                // A teammate takes over this slot: start where their own cursor is.
                v.x = g_v[picker].x; v.y = g_v[picker].y;
            }
        }
        v.picker = picker;
        v.active = picker >= 0;
    }
}

// The slot a player is currently steering in the character phase: their first slot (own slot first)
// that isn't locked yet; if all are locked, the last one they locked (so back can unlock it).
int ActiveSlotOf(int side, int player) {
    int order[3], n = 0;
    if (player % 2 == side) order[n++] = player / 2;
    for (int s = 0; s < 3; s++) if (Owner(side, s) != player) order[n++] = s;
    int last = -1;
    for (int i = 0; i < n; i++) {
        VCursor& v = g_v[Owner(side, order[i])];
        if (v.picker != player) continue;
        if (v.state == State::Browse) return order[i];
        last = order[i];
    }
    return last;
}

void UnlockAll(Team& t, int side) {
    for (int s = 0; s < 3; s++) {
        VCursor& v = g_v[Owner(side, s)];
        v.assistDone = false;
        if (v.state == State::Menu) v.state = State::Locked;
    }
    t.phase = Phase::Chars;
    t.turn = -1;
}

// The slot whose colour a player is choosing: their first unlocked slot (own first); if all are locked,
// the last one (so back can unlock it).
int ColorSlotOf(int side, int player) {
    int order[3], n = 0;
    if (player % 2 == side) order[n++] = player / 2;
    for (int s = 0; s < 3; s++) if (Owner(side, s) != player) order[n++] = s;
    int last = -1;
    for (int i = 0; i < n; i++) {
        VCursor& v = g_v[Owner(side, order[i])];
        if (v.picker != player) continue;
        if (!v.colorLocked) return order[i];
        last = order[i];
    }
    return last;
}

// ---- Presets panel -----------------------------------------------------------------------------------
// The team's lead player = whoever runs its first slot (its owner, or the first connected teammate; in a
// Simultaneous cell the cell's player of that side).
int Lead(int side) {
    int p = g_v[Owner(side, 0)].picker;
    return p >= 0 && input::Connected(p) ? p : -1;
}

// The panel can open while the team is still choosing characters (preset selects never).
int ChalList() { return presets::kChalList + selgame::BossChallengers(); }
bool ChalRec(int rec) { return rec != selgame::kBossRec && selgame::ClashSeat(rec); }   // a challenger's record (Boss Clash)
bool PanelAllowed(int side) {
    if (selgame::BossClash() && side == 0 && selgame::BossChallengers() > 2) {   // (some challengers sit on the boss's side: not once that side is past its characters)
        const Phase o = g_team[1].phase;
        if (o != Phase::None && o != Phase::Chars) return false;
    }
    return !g_s->preset && g_team[side].phase == Phase::Chars && Lead(side) >= 0;
}

// Colour choice (0..5 built-in, 6.. custom) for a preset pick: its skin by name, else the built-in colour.
int ColorOf(const presets::Pick& q, bool* missing) {
    *missing = false;
    if (q.skin.empty()) return q.color >= 0 && q.color < skins::kBuiltIn ? q.color : 0;
    for (int i = 0, n = skins::Count(q.ch); i < n; i++)
        if (const skins::Palette* p = skins::Get(q.ch, i)) if (p->name == q.skin) return skins::kBuiltIn + i;
    *missing = true;   // skin deleted / renamed since: its built-in colour instead
    return q.color >= 0 && q.color < skins::kBuiltIn ? q.color : 0;
}

// Locks the team's slots to a preset (characters now; the assist turns and colours follow by themselves).
bool LoadPreset(int side, const presets::Preset& pr) {
    if (pr.size != g_size[side]) return false;
    for (int k = 0; k < pr.size; k++) {
        int x, y;
        if (!CellOf(pr.picks[k].ch, &x, &y)) { Logf("presets: char 0x%02X not on the grid", pr.picks[k].ch); return false; }
    }
    for (int k = 0; k < pr.size; k++) {
        const presets::Pick& q = pr.picks[k];
        VCursor& v = g_v[Owner(side, k)];
        int x = 0, y = 0;
        CellOf(q.ch, &x, &y);
        bool missing = false;
        v.x = x; v.y = y;
        v.state = State::Locked;
        v.lockId = q.ch;
        v.menu = v.lockAssist = q.assist % 3;
        v.colorSet = ColorOf(q, &missing);
        v.colorLocked = false;
        Logf("presets: side %d slot %d <- char 0x%02X assist %c colour %d%s", side + 1, k + 1, q.ch, "abg"[q.assist % 3],
             v.colorSet, missing ? " (skin missing: built-in colour)" : "");
    }
    g_team[side].loaded = true;
    return true;
}

// ---- Hero Clash preset tabs (TheSplitScreenGuy 2026-11-25) ---------------------------------------------------------
// The lead can load a 1-hero preset into the slot they are choosing, a team preset (the usual), or - while the
// other team hasn't got past its characters -
// a whole line-up (every fighter, seat order 1P 2P 3P ...). LB / RB switch tabs while the panel is open.
int Total() { return g_size[0] + g_size[1]; }
bool WholeAllowed(int side) {
    const Phase o = g_team[side ^ 1].phase;
    // (line-ups are stored under sizes 4..6, so a 2- or 3-fighter Hero Clash has none: they'd mix with team presets)
    // Also with players on the other team (TheSplitScreenGuy 2026-11-25: everyone's favourites in one go); they can still
    // unlock their own seat and pick again. Only while the other team hasn't got past its characters.
    return Total() > 3 && Total() <= presets::kMaxSize && (o == Phase::None || o == Phase::Chars);
}
int Tabs(int side, int out[3]) {
    int n = 0;
    if (g_partyActive && selgame::BossClash()) { out[0] = side == selgame::kBossRec % 2 ? 1 : selgame::BossChallengers(); return 1; }   // one list each: PanelList
    if (g_partyActive && selgame::HeroClash()) {
        if (g_size[side] > 1) out[n++] = 1;
        out[n++] = g_size[side];
        if (WholeAllowed(side)) out[n++] = Total();
    } else if (g_partyActive && selgame::ArcadeLaunch()) {
        // Arcade (TheSplitScreenGuy 2026-12-19): 1 hero (the slot the lead is choosing) and the team. The team IS the whole
        // line-up here - the other team is the arcade's CPU - so there is no separate line-up tab.
        if (g_size[side] > 1) out[n++] = 1;
        out[n++] = g_size[side];
    } else {
        out[n++] = g_size[side];
    }
    return n;
}
int TabSize(int side) {
    int t[3], n = Tabs(side, t);
    int& i = g_team[side].panelTab;
    // Opens on the whole line-up tab when it's offered (TheSplitScreenGuy 2026-12-17: Hero Clash), else the team's own presets.
    if (i < 0 && WholeAllowed(side) && g_partyActive && selgame::HeroClash() && n > 1 && t[n - 1] == Total()) i = n - 1;
    if (i < 0) for (int k = 0; k < n; k++) if (t[k] == g_size[side]) i = k;
    if (i < 0 || i >= n) i = (std::min)((std::max)(i, 0), n - 1);
    return t[i];
}
// The list the side's panel shows. Boss Clash (TheSplitScreenGuy 2026-12-30): the boss player only sees the boss presets, the challengers the
// ones for as many challengers as the Controllers screen has.
int PanelList(int side) {
    if (!g_partyActive || !selgame::BossClash()) return TabSize(side);
    return side == selgame::kBossRec % 2 ? presets::kBossList : ChalList();
}
void ApplyPick(VCursor& v, const presets::Pick& q, const char* what, int owner) {
    int x = 0, y = 0;
    CellOf(q.ch, &x, &y);
    bool missing = false;
    v.x = x; v.y = y;
    v.state = State::Locked;
    v.lockId = q.ch;
    v.menu = v.lockAssist = q.assist % 3;
    v.colorSet = ColorOf(q, &missing);
    v.colorLocked = false;
    v.rndSkin = false;
    v.fromPreset = true;
    Logf("presets: %s: player slot %d <- char 0x%02X assist %c colour %d%s", what, owner + 1, q.ch, "abg"[q.assist % 3],
         v.colorSet, missing ? " (skin missing: built-in colour)" : "");
}
// 1 hero: the slot the lead is choosing now (their next unlocked one).
bool LoadSingle(int side, int lead, const presets::Preset& pr) {
    int x, y;
    if (pr.size != 1 || !CellOf(pr.picks[0].ch, &x, &y)) return false;
    int s = ActiveSlotOf(side, lead);
    if (s < 0) return false;
    ApplyPick(g_v[Owner(side, s)], pr.picks[0], "1 hero", Owner(side, s));
    return true;
}
// Whole line-up: pick k -> player k (side k % 2, slot k / 2).
bool LoadWhole(int side, const presets::Preset& pr) {
    if (pr.size != Total() || !WholeAllowed(side)) return false;
    int x, y;
    for (int k = 0; k < pr.size; k++) if (!CellOf(pr.picks[k].ch, &x, &y)) return false;
    for (int k = 0; k < pr.size; k++) ApplyPick(g_v[k], pr.picks[k], "line-up", k);
    bool otherEmpty = true;
    for (int s = 0; s < 3; s++) if (input::Connected(Owner(side ^ 1, s))) otherEmpty = false;
    if (otherEmpty && !SplitSelect()) { g_lineupBoth = true; Logf("presets: line-up for an empty team %d: both teams pick at once", (side ^ 1) + 1); }
    return true;
}
// ---- Boss Clash presets ----
presets::Pick PickOf(const VCursor& v) {
    presets::Pick q;
    q.ch = v.lockId;
    q.assist = v.lockAssist % 3;
    q.color = skins::BaseSet(v.lockId, v.colorSet);
    if (v.colorSet >= skins::kBuiltIn)
        if (const skins::Palette* p = skins::Get(v.lockId, v.colorSet - skins::kBuiltIn)) q.skin = p->name;
    return q;
}
bool LoadBossClash(int side, const presets::Preset& pr) {   // at the select: the boss, or every challenger
    int x, y;
    for (int k = 0; k < pr.size; k++) if (!CellOf(pr.picks[k].ch, &x, &y)) return false;
    if (side == selgame::kBossRec % 2) {
        if (pr.list != presets::kBossList) return false;
        ApplyPick(g_v[selgame::kBossRec], pr.picks[0], "boss", selgame::kBossRec);
        for (int r = 0; r < selgame::kBossSetN; r++) selgame::SetBossSet(r, pr.boss[r]);
        return true;
    }
    if (pr.list != ChalList()) return false;
    int k = 0;
    for (int r = 0; r < 6 && k < pr.size; r++) if (ChalRec(r)) ApplyPick(g_v[r], pr.picks[k++], "challengers", r);
    bool otherEmpty = true;
    for (int s = 0; s < 3; s++) if (input::Connected(Owner(side ^ 1, s))) otherEmpty = false;
    if (otherEmpty && pr.size > 2) g_lineupBoth = true;
    return true;
}
presets::Preset BossNowPreset() {
    presets::Preset pr;
    pr.size = 1; pr.list = presets::kBossList;
    pr.picks[0] = PickOf(g_v[selgame::kBossRec]);
    pr.picks[0].assist = 0;
    for (int r = 0; r < selgame::kBossSetN; r++) pr.boss[r] = selgame::BossSet(r);
    const char* nm = sprdata::CharName(pr.picks[0].ch);
    pr.name = nm && *nm ? nm : "?";
    if (pr.boss[0] != 100) pr.name += std::string(" ") + selgame::BossSetValue(0, pr.boss[0]);
    return pr;
}
int SaveChallengers() {
    presets::Preset pr;
    pr.size = selgame::BossChallengers(); pr.list = ChalList();
    int k = 0;
    for (int r = 0; r < 6 && k < pr.size; r++) {
        if (!ChalRec(r)) continue;
        pr.picks[k] = PickOf(g_v[r]);
        pr.picks[k].assist = 0;
        const char* nm = sprdata::CharName(pr.picks[k++].ch);
        if (!pr.name.empty()) pr.name += " / ";
        pr.name += nm && *nm ? nm : "?";
    }
    return presets::Add(pr);
}
// RB once both teams are locked: every fighter as one preset (Hero Clash).
void SaveAll() {
    presets::Preset pr;
    pr.size = Total();
    for (int k = 0; k < pr.size; k++) {
        const VCursor& v = g_v[k];
        presets::Pick& q = pr.picks[k];
        q.ch = v.lockId;
        q.assist = v.lockAssist % 3;
        q.color = skins::BaseSet(v.lockId, v.colorSet);
        if (v.colorSet >= skins::kBuiltIn)
            if (const skins::Palette* p = skins::Get(v.lockId, v.colorSet - skins::kBuiltIn)) q.skin = p->name;
        if (!pr.name.empty()) pr.name += " / ";
        const char* nm = sprdata::CharName(v.lockId);
        pr.name += nm && *nm ? nm : "?";
    }
    int r = presets::Add(pr);
    g_s->allMsg = r > 0 ? 1 : r == 0 ? 2 : 3;
    g_s->allTimer = 150;
    sndrep::PlaySelectSound(0, r >= 0 ? sndrep::SelectSound::Pick : sndrep::SelectSound::Move);
}
// Both teams have locked everything (also while the stage / music selectors hold the last team's confirm).
bool AllLocked() {
    for (int s = 0; s < 2; s++) {
        const Phase ph = g_team[s].phase;
        if (ph == Phase::Commit || ph == Phase::Done) continue;
        if (ph != Phase::Colors) return false;
        for (int k = 0; k < 3; k++) if (!g_v[Owner(s, k)].colorLocked) return false;
    }
    return true;
}
bool CanSaveAll() {
    // not while the stage / music selector is up: there RB switches the stage tabs (TheSplitScreenGuy 2026-12-05: RB saved the
    // line-up and switched tabs)
    return g_partyActive && selgame::HeroClash() && !selgame::BossClash() && !g_s->preset && !g_s->stage.open && !g_s->stage.waiting &&
           !g_s->music.open && Total() > 3 && Total() <= presets::kMaxSize &&
           AllLocked() && (g_s->allMsg == 0 || (g_s->allMsg == 3 && !g_s->allTimer));
}

// Saves the team's locked picks as a preset (Y after the colour step).
void SaveTeam(int side) {
    Team& t = g_team[side];
    presets::Preset pr;
    pr.size = g_size[side];
    for (int k = 0; k < pr.size; k++) {
        const VCursor& v = g_v[Owner(side, k)];
        presets::Pick& q = pr.picks[k];
        q.ch = v.lockId;
        q.assist = v.lockAssist % 3;
        q.color = skins::BaseSet(v.lockId, v.colorSet);
        if (v.colorSet >= skins::kBuiltIn)
            if (const skins::Palette* p = skins::Get(v.lockId, v.colorSet - skins::kBuiltIn)) q.skin = p->name;
        if (!pr.name.empty()) pr.name += " / ";
        const char* nm = sprdata::CharName(v.lockId);
        pr.name += nm && *nm ? nm : "?";
    }
    int r = presets::Add(pr);
    t.saveMsg = r > 0 ? 1 : r == 0 ? 2 : 3;
    t.saveTimer = 150;
    sndrep::PlaySelectSound(side, r >= 0 ? sndrep::SelectSound::Pick : sndrep::SelectSound::Move);
}

// ---- Stage selector ------------------------------------------------------------------------------------
// Party Edition Versus / Training (VersusMode() >= 0 also covers Training settings launches; Arcade and
// direct launches are -1), never in preset selects (same-characters rematch, Simultaneous final match).
constexpr int kStageCols = 6;
// Up / down a row in a stage grid of n cells (rows of kStageCols from cell 0; the last row may be short). Down from the
// last row wraps to the top row; down into a short last row that has no cell in this column lands on its last cell
// (TheSplitScreenGuy 2026-12-19: down on page 3's bottom row went to page 1, skipping a short page 4). Up from the top row goes to
// the last row (its last cell when the column isn't there).
int StageRowStep(int c, int n, bool down) {
    if (n <= 0) return 0;
    const int col = c % kStageCols, lastRow = (n - 1) / kStageCols;
    if (down) {
        if (c / kStageCols >= lastRow) return (std::min)(col, n - 1);
        return (std::min)(c + kStageCols, n - 1);
    }
    if (c >= kStageCols) return c - kStageCols;
    return (std::min)(lastRow * kStageCols + col, n - 1);
}
constexpr int kStageN = stages::kCount + 1;   // RANDOM + every stage = 18 = 3 rows of 6
constexpr uintptr_t kStageOff = 0x6D04;       // S+0x6D04 = stage id (stages.h)
bool StageAllowed() { return g_partyActive && selgame::VersusMode() >= 0 && !g_s->preset; }
bool Choosing(Phase ph) { return ph == Phase::Chars || ph == Phase::Assist || ph == Phase::Colors; }
// A team that has just locked every colour waits for the stage when it is the last one still choosing (the
// other team is already entered / entering, or left to the game).
// A team with nobody connected stays Phase::None until this team is Done, then this team's players pick it
// (AssignPickers: CPU team, Hero Clash bots, single player) - it still has its picks ahead, so the selector
// waits for it (TheSplitScreenGuy 2026-11-24: alone in Hero Clash the selector came up between team 1 and team 2).
bool PicksAhead(int side) {
    const Phase ph = g_team[side].phase;
    return Choosing(ph) || (ph == Phase::None && g_size[side] > 0);
}
// Simultaneous split (vsel instances = cells; SetSizeOverride is only set there): the cells' stage files load
// into the same memory (0xD82D000 / 0xD85D000 are not per match), so every cell must use one stage - three
// different ones crashed the game (log 2026-11-23). Cell 1 (instance 0) shows the selector; the other cells
// hold their last team the same way until it has chosen, then force that stage too.
int g_splitStage = -1;
bool SplitSelect() { return g_sizeOverride != 0; }
// The cell that chooses: the first one with a real player (TheSplitScreenGuy 2026-12-29: alone in 6P, match 1's CPUs chose the
// stage and the song at random). Nobody at all, or an all-CPU game with a director's controller: cell 1.
int g_hostCell = 0;   // set when a cell's select starts, so a controller lost later doesn't move the open selector
int HostCell() { return SplitSelect() ? g_hostCell : 0; }
int FindHostCell() {
    if (!SplitSelect() || input::DirectorOn()) return 0;
    input::PadInfo pads[24];
    const int n = input::Pads(pads, 24);
    for (int k = 0; k < kInstances; k++)
        for (int i = 0; i < n; i++)
            if (pads[i].player >= 0 && (pads[i].player == simul::CellPlayer(k, 0) || pads[i].player == simul::CellPlayer(k, 1))) return k;
    return 0;
}
// Stage, then music (TheSplitScreenGuy 2026-11-24): both chosen before the held last pick is released. Simultaneous cells
// 2 / 3 wait until cell 1 is through with all of it (one music for the whole game, chosen in cell 1). With only the stage
// they started while cell 1 was still in the Danger Room / music screens, where B goes back (TheSplitScreenGuy 2026-12-26).
bool StageWanted(int side) {
    bool done = g_s->stage.chosen && (g_s->music.chosen || (SplitSelect() && Instance() != HostCell()));
    return StageAllowed() && !done && !PicksAhead(side ^ 1);
}

// e184: a tournament played One at a Time: no pair leaves its select while another one is still picking (the first pair's fight
// started, half hidden, behind the others' select). True once every other cell has its picks (and the host the stage and music).
bool PairsReady() {
    for (int k = 0; k < kInstances; k++) {
        const auto& s = g_states[k];
        if (k == Instance() || !s.wasInSelect || s.preset) continue;
        if (k == HostCell() ? !s.music.chosen : !(s.stage.waiting || s.stage.chosen)) return false;
    }
    return true;
}
bool PairsWait() { return SplitSelect() && selgame::OneAtATime() && !g_s->preset && !PairsReady(); }

// ---- Danger Room screens (TheSplitScreenGuy 2026-12-17) -------------------------------------------------------------------
drset::Settings g_dr;
// Presets (TheSplitScreenGuy 2026-12-24; drset.h, made in the editor only): PRESET row above START -> a list, CUSTOM (the player's
// own settings) first. While one is on, g_dr = its settings: every row shows them, none can be changed, and nothing is
// saved; the own settings wait in g_drOwn.
std::vector<drset::Preset> g_drPresets;
std::vector<int> g_drPresetN;          // stages each one gives here (counted when the list opens; [0] = CUSTOM)
int g_drPreset = -1;                   // -1 = CUSTOM
drset::Settings g_drOwn;
std::string g_drMsg;                   // shown in place of the stage count
int g_drMsgTo = 0;                     // ... until this frame of the screen
constexpr int kDrSubFilters = 1000, kDrSubPresets = 1001;   // MusicView::drSub: the MORE FILTERS / PRESET lists
void DrSaveOwn() { if (g_drPreset < 0) drset::Save(g_dr); }
bool IsTestId(const std::string& id) { return id.size() > 5 && id.compare(id.size() - 5, 5, "-test") == 0; }
// The stages a Danger Room can show here (offered in this mode, no Danger Rooms, no test stages).
std::vector<const customstage::Entry*> DrCandidates() {
    std::vector<const customstage::Entry*> v;
    for (const auto& e : CustomStages()) if (!e.cycle && !IsTestId(e.id)) v.push_back(&e);
    return v;
}
std::vector<int> DrStageTabs() {   // the stage tabs that hold candidates, in the selector's order
    int tabs[kStageTabMax + 2];
    const int nt = StageTabs(tabs);
    const auto c = DrCandidates();
    std::vector<int> v;
    for (int i = 0; i < nt; i++) {
        const int t = tabs[i];
        if (t == kTabFav || t == customstage::kTabDangerRoom) continue;
        for (const auto* e : c) if (e->tabs & (1ull << t)) { v.push_back(t); break; }
    }
    return v;
}
bool DrTabOff(const customstage::Entry& e) {
    for (int t = 0; t < 64; t++) if ((e.tabs & (1ull << t)) && drset::Has(g_dr.offTabs, customstage::TabName(t))) return true;
    return false;
}
const char* DrFiltered(const customstage::Entry& e) {   // why the filters leave it out (nullptr = they don't)
    if (g_dr.floor == 1 && !e.floors) return "NO FLOOR BREAKS";
    if (g_dr.floor == 2 && e.floors) return "FLOOR BREAKS";
    if (g_dr.favOnly && !IsFavCustom(e.id)) return "NOT A FAVOURITE";
    if (!drset::TraitsPass(g_dr, e.traits)) return "FILTERED OUT";
    return nullptr;
}
bool DrListed(const std::string& id) { return g_dr.useList ? drset::Has(g_dr.list, id) : !drset::Has(g_dr.offStages, id); }   // ticked
bool DrStageOn(const customstage::Entry& e) { return DrListed(e.id) && !DrTabOff(e) && !DrFiltered(e); }
std::vector<int> DrGames() { int g[music::kGames]; const int n = music::Tabs(g); return std::vector<int>(g, g + n); }
std::vector<int> DrSongs(int game) {
    std::vector<int> v;
    const auto& tr = music::Tracks();
    for (int i = 0; i < int(tr.size()); i++) if (tr[size_t(i)].game == game) v.push_back(i);
    return v;
}
constexpr int kDrOptRows = 6;   // (+ MORE FILTERS, 2026-12-24) STAGES page: floor breaks, favourites, time per stage, platforms (TheSplitScreenGuy 2026-12-19), start floor (2026-12-21)
const char* kDrStartFloor[2] = {"FLOOR 1", "RANDOM FLOOR"};
const char* kDrPlat[3] = {"ON", "OFF", "RANDOM PER STAGE"};
int DrOptRows(int page) { return page == 0 ? kDrOptRows : 2; }   // MUSIC page: when the song changes (TheSplitScreenGuy 2026-12-19), favourites only
const char* kDrSwitch[2] = {"WHEN THE SONG ENDS", "WHEN THE STAGE CHANGES"};
const char* SecsName(int s) {
    static char b[16];
    if (s == 0) return "STAGE'S OWN";
    if (s == 1) return "RANDOM 10-30 S";
    _snprintf_s(b, _TRUNCATE, "%d S", s);
    return b;
}
std::string Upper(std::string s) { for (auto& ch : s) ch = char(toupper(static_cast<unsigned char>(ch))); return s; }
// A preset's name in the select font (capitals, plain letters only)
std::string DrName(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 0x80 && c < 0xC0) continue;   // (the rest of a letter already shown as ?)
        o += c >= 0x80 ? '?' : c < 32 ? ' ' : char(toupper(c));
    }
    return o;
}
// MORE FILTERS: {row, its values, how many, the setting}
struct DrFilter { const char* label; const char* v[3]; int n; int drset::Settings::*p; };
const DrFilter kDrFilters[] = {
    {"ORDER", {"SHUFFLED", "ONE AFTER THE OTHER", ""}, 2, &drset::Settings::order},
    {"HERO CLASH PLATFORMS", {"ANY", "ONLY STAGES WITH THEM", "ONLY STAGES WITHOUT"}, 3, &drset::Settings::ledges},
    {"VOID (DEADLY FALLS)", {"ANY", "ONLY WITH A VOID", "NO VOID"}, 3, &drset::Settings::voids},
    {"RIDES (MOVING STAGES)", {"ANY", "ONLY RIDES", "NO RIDES"}, 3, &drset::Settings::moving},
    {"STAGE SOUNDS", {"ANY", "ONLY WITH SOUNDS", "ONLY WITHOUT"}, 3, &drset::Settings::sounds},
    {"STAGE EVENTS", {"ANY", "ONLY WITH EVENTS", "ONLY WITHOUT"}, 3, &drset::Settings::events},
    {"STAGE SIZE", {"ANY", "BIG STAGES", "SMALL STAGES"}, 3, &drset::Settings::size}};
constexpr int kDrFilterN = int(sizeof(kDrFilters) / sizeof(kDrFilters[0]));
std::vector<DrRow> BuildDrRows(int page, int sub) {
    std::vector<DrRow> r;
    if (sub == kDrSubFilters) {
        for (const auto& f : kDrFilters) r.push_back({f.label, f.v[(std::max)(0, (std::min)(f.n - 1, g_dr.*f.p))], -1, false, false});
        return r;
    }
    if (sub == kDrSubPresets) {
        for (int i = -1; i < int(g_drPresets.size()); i++) {
            DrRow w;
            w.label = i < 0 ? "CUSTOM - YOUR OWN SETTINGS" : DrName(g_drPresets[size_t(i)].name);
            w.check = i == g_drPreset ? 1 : 0;
            char b[32];
            const int k = size_t(i + 1) < g_drPresetN.size() ? g_drPresetN[size_t(i + 1)] : 0;
            _snprintf_s(b, _TRUNCATE, k == 1 ? "%d STAGE" : k ? "%d STAGES" : "NO STAGES HERE", k);
            w.value = b;
            r.push_back(w);
        }
        return r;
    }
    if (page == 0) {
        const auto tabs = DrStageTabs();
        const auto c = DrCandidates();
        if (sub >= 0 && sub < int(tabs.size())) {
            const int t = tabs[size_t(sub)];
            const bool tabOff = drset::Has(g_dr.offTabs, customstage::TabName(t));
            for (const auto* e : c) {
                if (!(e->tabs & (1ull << t))) continue;
                DrRow w;
                w.label = Upper(e->name);
                w.check = DrListed(e->id) ? 1 : 0;
                if (w.check && tabOff) w.value = "TAB OFF";
                else if (w.check && DrTabOff(*e)) w.value = "OTHER TAB OFF";
                else if (w.check && DrFiltered(*e)) w.value = DrFiltered(*e);
                r.push_back(w);
            }
            return r;
        }
        static const char* kFloor[3] = {"ANY", "ONLY WITH FLOOR BREAKS", "NONE WITH FLOOR BREAKS"};
        r.push_back({"FLOOR BREAKS", kFloor[g_dr.floor], -1, false, false});
        r.push_back({"FAVOURITES ONLY", g_dr.favOnly ? "ON" : "OFF", -1, false, false});
        r.push_back({"TIME PER STAGE", SecsName(g_dr.secs), -1, false, false});
        r.push_back({"PLATFORMS", kDrPlat[g_dr.platforms], -1, false, false});
        r.push_back({"START FLOOR", kDrStartFloor[g_dr.startFloor ? 1 : 0], -1, false, false});
        int inUse = 0;
        for (const auto& f : kDrFilters) if (g_dr.*f.p) inUse++;
        r.push_back({"MORE FILTERS", inUse ? std::to_string(inUse) + " IN USE" : "NONE IN USE", -1, true, false});
        for (int t : tabs) {
            int on = 0, all = 0, listed = 0;
            for (const auto* e : c) {
                if (!(e->tabs & (1ull << t))) continue;
                all++;
                if (DrListed(e->id)) listed++;
                if (DrStageOn(*e)) on++;
            }
            DrRow w;
            w.label = Upper(customstage::TabName(t));
            w.check = drset::Has(g_dr.offTabs, customstage::TabName(t)) ? 0 : listed == all ? 1 : listed ? 2 : 0;
            char b[32];
            _snprintf_s(b, _TRUNCATE, "%d / %d", on, all);
            w.value = b;
            w.more = true;
            r.push_back(w);
        }
    } else {
        const auto games = DrGames();
        const auto& tr = music::Tracks();
        if (sub >= 0 && sub < int(games.size())) {
            const bool gameOff = drset::Has(g_dr.offGames, music::TabName(games[size_t(sub)]));
            for (int i : DrSongs(games[size_t(sub)])) {
                DrRow w;
                w.label = Upper(tr[size_t(i)].name);
                w.check = drset::Has(g_dr.offSongs, tr[size_t(i)].file) ? 0 : 1;
                if (w.check && gameOff) w.value = "GAME OFF";
                else if (w.check && g_dr.musicFavOnly && !music::IsFavorite(i)) w.value = "NOT A FAVOURITE";
                r.push_back(w);
            }
            return r;
        }
        r.push_back({"NEXT SONG", kDrSwitch[g_dr.musicSwitch ? 1 : 0], -1, false, false});
        r.push_back({"FAVOURITE SONGS ONLY", g_dr.musicFavOnly ? "ON" : "OFF", -1, false, false});
        for (int g : games) {
            const auto s = DrSongs(g);
            int listed = 0;
            for (int i : s) if (!drset::Has(g_dr.offSongs, tr[size_t(i)].file) && (!g_dr.musicFavOnly || music::IsFavorite(i))) listed++;
            const bool off = drset::Has(g_dr.offGames, music::TabName(g));
            DrRow w;
            w.label = music::TabName(g);
            w.check = off ? 0 : listed == int(s.size()) ? 1 : listed ? 2 : 0;
            char b[32];
            _snprintf_s(b, _TRUNCATE, "%d / %d", off ? 0 : listed, int(s.size()));
            w.value = b;
            w.more = true;
            r.push_back(w);
        }
    }
    r.push_back({"PRESET", g_drPreset < 0 ? "CUSTOM" : DrName(g_drPresets[size_t(g_drPreset)].name), -1, true, false});
    DrRow st;
    st.label = "START THE DANGER ROOM";
    st.start = true;
    r.push_back(st);
    return r;
}
int DrStageCount() { int n = 0; for (const auto* e : DrCandidates()) if (DrStageOn(*e)) n++; return n; }
int DrMissing() {   // a preset's hand-picked stages that aren't here (deleted, switched off, not for this mode)
    if (!g_dr.useList) return 0;
    const auto c = DrCandidates();
    int n = 0;
    for (const auto& id : g_dr.list) if (std::none_of(c.begin(), c.end(), [&](const customstage::Entry* e) { return e->id == id; })) n++;
    return n;
}
void DrSay(const char* s) { g_drMsg = s; g_drMsgTo = g_s->music.frames + 150; }
// CUSTOM (-1) or a preset for this match; the player's own settings are only put aside, never written.
void DrPickPreset(int i) {
    if (g_drPreset < 0) g_drOwn = g_dr;
    g_drPreset = i >= 0 && i < int(g_drPresets.size()) ? i : -1;
    g_dr = g_drPreset < 0 ? g_drOwn : g_drPresets[size_t(g_drPreset)].s;
    g_drMsgTo = 0;
}
void DrCountPresets() {
    const drset::Settings now = g_dr;
    g_drPresetN.clear();
    g_dr = g_drPreset < 0 ? now : g_drOwn;
    g_drPresetN.push_back(DrStageCount());
    for (const auto& p : g_drPresets) { g_dr = p.s; g_drPresetN.push_back(DrStageCount()); }
    g_dr = now;
}
int DrSongCount() {
    music::SetDangerRoomOff(g_dr.offGames, g_dr.offSongs, g_dr.musicFavOnly);
    int n = 0;
    for (const auto& t : music::Tracks()) if (music::DangerRoomSongOn(t)) n++;
    return n;
}
bool IsDangerRoomPick() {
    const std::string id = customstage::MatchStage();
    if (id.empty()) return false;
    for (const auto& e : customstage::List()) if (e.id == id) return e.cycle;
    return false;
}
void OpenDr() {
    auto& m = g_s->music;
    music::Reload();
    g_dr = drset::Load();
    g_drPreset = -1;   // (a preset is for one match: CUSTOM again each time)
    g_drMsgTo = 0;
    g_drPresets = drset::Presets();
    if (!drset::Exists()) {   // no settings yet: the stages the editor's old Danger Room page ticked (the stage's "cycle" list)
        const std::string id = customstage::MatchStage();
        for (const customstage::Entry& e : CustomStages())
            if (e.id == id && !e.cycleList.empty())
                for (const auto* c : DrCandidates())
                    if (std::find(e.cycleList.begin(), e.cycleList.end(), c->id) == e.cycleList.end()) g_dr.offStages.push_back(c->id);
    }
    m.open = true;
    m.dr = true;
    m.frames = 0;
    m.mover = -1;
    m.drPage = 0;
    m.drSub = -1;
    m.drSel = int(BuildDrRows(0, -1).size()) - 1;   // on START: one press goes with the saved settings
    for (int p = 0; p < 6; p++) { m.prev[p] = input::Connected(p) ? input::Word(p) : 0; m.hold[p] = 0; }
    Logf("dangerroom: setup open (%d stages, %d songs on; %zu presets)", DrStageCount(), DrSongCount(), g_drPresets.size());
}
void DrStart() {
    auto& m = g_s->music;
    std::vector<std::string> ids;
    for (const auto* e : DrCandidates()) if (DrStageOn(*e)) ids.push_back(e->id);
    if (g_drPreset >= 0) {
        if (ids.empty()) {   // (all its stages deleted / switched off / filtered: say so, play nothing else instead)
            DrSay("NO STAGES LEFT IN THIS PRESET - PICK ANOTHER");
            Logf("dangerroom: preset \"%s\" has no stages here", g_drPresets[size_t(g_drPreset)].name.c_str());
            return;
        }
        if (g_dr.useList) {   // in the order of its list
            auto at = [&](const std::string& s) { return std::find(g_dr.list.begin(), g_dr.list.end(), s) - g_dr.list.begin(); };
            std::stable_sort(ids.begin(), ids.end(), [&](const std::string& a, const std::string& b) { return at(a) < at(b); });
        }
        Logf("dangerroom: preset \"%s\" (%d of its stages not here)", g_drPresets[size_t(g_drPreset)].name.c_str(), DrMissing());
    }
    DrSaveOwn();
    customstage::SetCycleChoice(ids, g_dr.secs, g_dr.order == 1);
    music::SetDangerRoomOff(g_dr.offGames, g_dr.offSongs, g_dr.musicFavOnly);
    music::SetCycleOnStage(g_dr.musicSwitch == 1);
    customstage::SetDangerPlatforms(g_dr.platforms);
    customstage::SetDangerStartFloor(g_dr.startFloor);
    music::Choose(music::kDangerRoom);
    m.open = false;
    m.dr = false;
    m.chosen = true;
    Logf("dangerroom: start - %zu stages, %d songs, time per stage %s, platforms %s, next song %s", ids.size(), DrSongCount(),
         SecsName(g_dr.secs), kDrPlat[g_dr.platforms], kDrSwitch[g_dr.musicSwitch ? 1 : 0]);
}
// Up / down a row (held = repeat), LB / RB the page, A toggles / changes / starts, RIGHT opens a tab's own list,
// LEFT / B close it, B on a page's main rows goes back to the stage selector, Y starts.
void DrUpdate() {
    auto& m = g_s->music;
    m.frames++;
    if (g_s->forceStage >= 0) g_s->forceSince = GetTickCount();   // (looking through the presets takes as long as it takes: ForceStage gives up after 2 min, and the match then ran on a random stage)
    auto rows = BuildDrRows(m.drPage, m.drSub);
    int n = int(rows.size());
    if (m.drSel >= n) m.drSel = n - 1;
    if (m.drSel < 0) m.drSel = 0;
    int leads[2] = {Lead(0), Lead(1)};
    if (leads[0] < 0 && leads[1] < 0)
        for (int p = 0; p < 6; p++) if (input::Connected(p)) { leads[0] = p; break; }
    if (leads[0] < 0 && leads[1] < 0 && g_s->nobody) {   // nobody to choose: the saved settings
        if (m.frames >= 45) DrStart();
        return;
    }
    for (int i = 0; i < 2; i++) {
        const int p = leads[i];
        if (p < 0 || (i == 1 && p == leads[0])) continue;
        const uint32_t w = input::Connected(p) ? input::Word(p) : 0;
        const uint32_t down = w & ~m.prev[p];
        m.prev[p] = w;
        const uint32_t raw = g_in[p].rawDown;
        if (m.frames < 12) continue;   // the press that confirmed the stage doesn't count
        const uint32_t dirs = w & kDirs;
        bool fire = (down & kDirs) != 0;
        if (dirs) { if (++m.hold[p] > 18 && (m.hold[p] - 18) % 4 == 0) fire = true; }
        else m.hold[p] = 0;
        const DrRow& row = rows[size_t(m.drSel)];
        auto moved = [&] { m.mover = p; sndrep::PlaySelectSound(i, sndrep::SelectSound::Move); };
        auto changed = [&] { DrSaveOwn(); m.mover = p; sndrep::PlaySelectSound(i, sndrep::SelectSound::Pick); };
        if (raw & input::kPadY) { m.mover = p; sndrep::PlaySelectSound(i, sndrep::SelectSound::Pick); DrStart(); return; }
        if (fire && (dirs & (game::kUp | game::kDown))) {
            m.drSel = (m.drSel + ((dirs & game::kUp) ? n - 1 : 1)) % n;
            moved();
            continue;
        }
        if (m.drSub < 0 && ((raw & (input::kPadLB | input::kPadRB)) || (down & (game::kA1 | game::kA2)))) {   // STAGES <-> MUSIC (LB / RB, or the assist buttons)
            m.drMainSel[m.drPage] = m.drSel;
            m.drPage ^= 1;
            m.drSel = m.drMainSel[m.drPage];
            moved();
            continue;
        }
        const bool right = fire && (dirs & game::kRight), left = fire && (dirs & game::kLeft);
        const bool a = (raw & input::kPadA) || (down & kAttack);
        if (m.drSub >= 0 && (left || (raw & input::kPadB))) {   // back to the page's main rows
            m.drSel = m.drMainSel[m.drPage];   // (the row it was opened from)
            m.drSub = -1;
            moved();
            continue;
        }
        if (m.drSub < 0 && (raw & input::kPadB)) {   // back to the stage selector
            DrSaveOwn();
            m.open = false;
            m.dr = false;
            g_s->stage.chosen = false;
            g_s->forceStage = -1;
            if (Instance() == HostCell() && SplitSelect()) g_splitStage = -1;
            sndrep::PlaySelectSound(i, sndrep::SelectSound::Move);
            Logf("dangerroom: player %d went back to the stage selector", input::RealPlayer(p) + 1);
            return;
        }
        if (row.start) { if (a) { m.mover = p; sndrep::PlaySelectSound(i, sndrep::SelectSound::Pick); DrStart(); return; } continue; }
        const bool presetRow = m.drSub < 0 && m.drSel == n - 2, filterRow = m.drSub < 0 && m.drPage == 0 && m.drSel == kDrOptRows - 1;
        if ((presetRow || filterRow) && (a || right)) {   // PRESET / MORE FILTERS: their lists (A opens them too)
            m.drMainSel[m.drPage] = m.drSel;
            m.drSub = presetRow ? kDrSubPresets : kDrSubFilters;
            m.drSel = presetRow ? g_drPreset + 1 : 0;
            if (presetRow) DrCountPresets();
            moved();
            return;   // (other rows now: the second player's press waits a frame)
        }
        if (presetRow || filterRow) continue;
        if (m.drSub == kDrSubPresets) {   // A picks it for this match, back to START
            if (!a) continue;
            DrPickPreset(m.drSel - 1);
            m.drSub = -1;
            m.drSel = int(BuildDrRows(m.drPage, -1).size()) - 1;
            m.mover = p;
            sndrep::PlaySelectSound(i, sndrep::SelectSound::Pick);
            Logf("dangerroom: player %d picked %s", input::RealPlayer(p) + 1, g_drPreset < 0 ? "CUSTOM" : g_drPresets[size_t(g_drPreset)].name.c_str());
            return;
        }
        if (g_drPreset >= 0 && (a || ((left || right) && !row.more))) {   // a preset's settings: look, don't change
            DrSay("PICK \"CUSTOM\" UNDER PRESET TO CHANGE THESE");
            moved();
            continue;
        }
        if (m.drSub == kDrSubFilters) {
            const int step = left ? -1 : (a || right) ? 1 : 0;
            if (!step) continue;
            const DrFilter& f = kDrFilters[m.drSel];
            g_dr.*f.p = (g_dr.*f.p + f.n + step) % f.n;
            changed();
            continue;
        }
        if (m.drSub < 0 && row.more && right) {   // a tab's / game's own list
            m.drMainSel[m.drPage] = m.drSel;
            m.drSub = m.drSel - DrOptRows(m.drPage);
            m.drSel = 0;
            moved();
            continue;
        }
        if (m.drPage == 0 && m.drSub < 0 && m.drSel < kDrOptRows) {   // the options: A / RIGHT next value, LEFT the one before
            const int step = left ? -1 : (a || right) ? 1 : 0;
            if (!step) continue;
            if (m.drSel == 0) g_dr.floor = (g_dr.floor + 3 + step) % 3;
            else if (m.drSel == 1) g_dr.favOnly = !g_dr.favOnly;
            else if (m.drSel == 3) g_dr.platforms = (g_dr.platforms + 3 + step) % 3;
            else if (m.drSel == 4) g_dr.startFloor = g_dr.startFloor ? 0 : 1;
            else {
                int k = 0;
                for (int q = 0; q < drset::kSecsN; q++) if (drset::kSecsChoices[q] == g_dr.secs) k = q;
                g_dr.secs = drset::kSecsChoices[(k + drset::kSecsN + step) % drset::kSecsN];
            }
            changed();
            continue;
        }
        if (m.drPage == 1 && m.drSub < 0 && m.drSel < DrOptRows(1)) {   // NEXT SONG / FAVOURITE SONGS ONLY: A / LEFT / RIGHT flip it
            if (!(left || right || a)) continue;
            if (m.drSel == 0) g_dr.musicSwitch = g_dr.musicSwitch ? 0 : 1;
            else g_dr.musicFavOnly = !g_dr.musicFavOnly;
            changed();
            continue;
        }
        if (!a) continue;
        if (m.drPage == 0) {
            const auto tabs = DrStageTabs();
            if (m.drSub < 0) {   // a whole tab on / off (on = every stage in it on)
                const int t = tabs[size_t(m.drSel - kDrOptRows)];
                const std::string tn = customstage::TabName(t);
                const bool turnOn = row.check != 1;
                drset::Set(g_dr.offTabs, tn, !turnOn);
                if (turnOn) for (const auto* e : DrCandidates()) if (e->tabs & (1ull << t)) drset::Set(g_dr.offStages, e->id, false);
            } else {
                const int t = tabs[size_t(m.drSub)];
                int k = 0;
                for (const auto* e : DrCandidates()) {
                    if (!(e->tabs & (1ull << t))) continue;
                    if (k++ == m.drSel) {
                        const bool turnOn = row.check == 0;
                        drset::Set(g_dr.offStages, e->id, !turnOn);
                        if (turnOn) drset::Set(g_dr.offTabs, customstage::TabName(t), false);
                        break;
                    }
                }
            }
        } else {
            const auto games = DrGames();
            const auto& tr = music::Tracks();
            if (m.drSub < 0) {
                const int g = games[size_t(m.drSel - DrOptRows(1))];
                const bool turnOn = row.check != 1;
                drset::Set(g_dr.offGames, music::TabName(g), !turnOn);
                if (turnOn) for (int s : DrSongs(g)) drset::Set(g_dr.offSongs, tr[size_t(s)].file, false);
            } else {
                const int g = games[size_t(m.drSub)];
                const auto s = DrSongs(g);
                const std::string& f = tr[size_t(s[size_t(m.drSel)])].file;
                const bool turnOn = row.check == 0;
                drset::Set(g_dr.offSongs, f, !turnOn);
                if (turnOn) drset::Set(g_dr.offGames, music::TabName(g), false);
            }
        }
        changed();
    }
}

// Music selector: the same lead players, a list (music::Entries), the cursor on the last choice.
void OpenMusic() {
    auto& m = g_s->music;
    if (m.open) return;
    if (IsDangerRoomPick()) { OpenDr(); return; }   // a Danger Room: its own screens
    m.dr = false;
    music::Reload();
    {   // the tab of the last choice (a track's game, a tab's random), else the last tab
        const int c = g_musicRow;
        const auto& tr = music::Tracks();
        if (c >= 0 && c < int(tr.size())) m.tab = tr[size_t(c)].game;
        else if (c <= music::kRandomGame0) m.tab = music::kRandomGame0 - c;
        else if (c == music::kRandomCustom) m.tab = music::kGameCustom;
        else if (c == music::kRandomMvc2) m.tab = 0;
        else if (c == music::kRandomFav) m.tab = music::kTabFav;
        if (g_musicTab == music::kTabFav && c >= 0 && music::IsFavorite(c)) m.tab = music::kTabFav;   // chosen from FAVORITES: back there
        int tabs[music::kSelectorTabs];
        const int nt = music::SelectorTabs(tabs);
        bool ok = false;
        for (int i = 0; i < nt; i++) ok |= tabs[i] == m.tab;
        if (!ok) m.tab = 0;
    }
    // Tests: party.ini [debug] testMusic = part of a track's name (capitals) puts the cursor on it (its tab)
    int testTrack = -1;
    if (!input::IniPath().empty()) {
        wchar_t tm[64] = {};
        GetPrivateProfileStringW(L"debug", L"testMusic", L"", tm, 64, input::IniPath().c_str());
        if (tm[0]) {
            std::string want;
            for (const wchar_t* q = tm; *q; q++) want += char(towupper(*q));
            const auto& tr = music::Tracks();
            for (int i = 0; i < int(tr.size()) && testTrack < 0; i++) if (tr[size_t(i)].name.find(want) != std::string::npos) testTrack = i;
            if (testTrack >= 0) { m.tab = tr[size_t(testTrack)].game; Logf("music: [debug] testMusic %s", tr[size_t(testTrack)].name.c_str()); }
        }
    }
    const auto e = music::Entries(m.tab);
    m.open = true;
    m.frames = 0;
    m.mover = -1;
    m.sel = 0;
    for (int i = 0; i < int(e.size()); i++) if (e[size_t(i)] == (testTrack >= 0 ? testTrack : g_musicRow)) m.sel = i;
    for (int p = 0; p < 6; p++) { m.prev[p] = input::Connected(p) ? input::Word(p) : 0; m.hold[p] = 0; }
    Logf("music: selector open (%zu entries, cursor on %s)", e.size(), music::EntryName(e[size_t(m.sel)]).c_str());
}

// Tests: party.ini [debug] testChars = up to 6 decimal char ids "a,b,c,d,e,f" (side 1 slots 1-3, then side 2)
// replace the character a cursor locks (player or CPU), as scripts can't steer cursors to a character.
void TestChar(int side, int s, int* id) {
    if (input::IniPath().empty()) return;
    wchar_t tc[64] = {};
    GetPrivateProfileStringW(L"debug", L"testChars", L"", tc, 64, input::IniPath().c_str());
    int ids[6], n = 0;
    for (const wchar_t* q = tc; *q && n < 6;) {
        while (*q == L' ' || *q == L',') q++;
        if (*q < L'0' || *q > L'9') break;
        ids[n++] = _wtoi(q);
        while (*q >= L'0' && *q <= L'9') q++;
    }
    int idx = side * 3 + s;
    if (idx < n && ids[idx] >= 0 && ids[idx] < 0x3B) {   // Abyss forms allowed since 2026-12-14 (boss cells)
        *id = ids[idx];
        Logf("select: [debug] testChars: side %d slot %d -> char 0x%02X", side + 1, s + 1, ids[idx]);
    }
}

// Tests: party.ini [debug] testColors = up to 6 colour choices "a,b,..." (same order as testChars; 0..5 built-in sets,
// 6.. = skins in the select list's order, -1 = the player's own choice), forced while the colours are chosen.
void TestColor(int side, int s, int* colorSet) {
    static ULONGLONG at = 0;
    static int cs[6] = {-1, -1, -1, -1, -1, -1};
    if (input::IniPath().empty()) return;
    if (GetTickCount64() - at > 2000) {
        at = GetTickCount64();
        wchar_t tc[64] = {};
        GetPrivateProfileStringW(L"debug", L"testColors", L"", tc, 64, input::IniPath().c_str());
        int n = 0;
        for (auto& c : cs) c = -1;
        for (const wchar_t* q = tc; *q && n < 6;) {
            while (*q == L' ' || *q == L',') q++;
            if (!*q) break;
            cs[n++] = _wtoi(q);
            if (*q == L'-') q++;
            while (*q >= L'0' && *q <= L'9') q++;
        }
    }
    const int c = cs[side * 3 + s];
    if (c >= 0 && *colorSet != c) { *colorSet = c; Logf("select: [debug] testColors: side %d slot %d -> colour %d", side + 1, s + 1, c); }
}

// ---- Stage favourites (TheSplitScreenGuy 2026-12-16): <game>\party_stages\favorites.ini, [favorites] mvc2 = 0B,04  custom = a|b
std::vector<int> g_favMvc2;
std::vector<std::string> g_favCustom;
bool g_favLoaded = false;
int g_favGen = 0;
std::wstring FavPath() {
    const std::wstring& ini = input::IniPath();
    const size_t k = ini.find_last_of(L"\\/");
    return k == std::wstring::npos ? std::wstring() : ini.substr(0, k) + L"\\party_stages\\favorites.ini";
}
void FavLoad() {
    if (g_favLoaded) return;
    g_favLoaded = true;
    const std::wstring path = FavPath();
    if (path.empty()) return;
    std::vector<wchar_t> buf(32768);
    GetPrivateProfileStringW(L"favorites", L"mvc2", L"", buf.data(), DWORD(buf.size()), path.c_str());
    for (const wchar_t* q = buf.data(); *q;) {
        wchar_t* end = nullptr;
        const long v = wcstol(q, &end, 16);
        if (end == q) { q++; continue; }
        if (v >= 0 && v < 0x40) g_favMvc2.push_back(int(v));
        q = end;
    }
    GetPrivateProfileStringW(L"favorites", L"custom", L"", buf.data(), DWORD(buf.size()), path.c_str());
    std::string cur;
    for (const wchar_t* q = buf.data();; q++) {
        if (*q == L'|' || !*q) { if (!cur.empty()) g_favCustom.push_back(cur); cur.clear(); if (!*q) break; }
        else cur.push_back(char(*q));
    }
}
void FavSave() {
    const std::wstring path = FavPath();
    if (path.empty()) return;
    std::wstring m, c;
    for (int id : g_favMvc2) { wchar_t h[8]; swprintf_s(h, L"%s%02X", m.empty() ? L"" : L",", id); m += h; }
    for (const auto& s : g_favCustom) { if (!c.empty()) c += L'|'; c += std::wstring(s.begin(), s.end()); }
    WritePrivateProfileStringW(L"favorites", L"mvc2", m.c_str(), path.c_str());
    WritePrivateProfileStringW(L"favorites", L"custom", c.c_str(), path.c_str());
}
// Star / unstar (X on the selector): an MvC2 stage id, or a custom stage id (stageId < 0).
void FavToggle(int stageId, const std::string& custom) {
    FavLoad();
    bool on;
    if (stageId >= 0) {
        auto it = std::find(g_favMvc2.begin(), g_favMvc2.end(), stageId);
        on = it == g_favMvc2.end();
        if (on) g_favMvc2.push_back(stageId); else g_favMvc2.erase(it);
        Logf("stage: favourite %s %02X %s", on ? "added" : "removed", stageId, stages::Name(stageId));
    } else {
        auto it = std::find(g_favCustom.begin(), g_favCustom.end(), custom);
        on = it == g_favCustom.end();
        if (on) g_favCustom.push_back(custom); else g_favCustom.erase(it);
        Logf("stage: favourite %s custom stage %s", on ? "added" : "removed", custom.c_str());
    }
    g_favGen++;
    FavSave();
}

}  // namespace

bool IsFavStage(int stageId) { FavLoad(); return std::find(g_favMvc2.begin(), g_favMvc2.end(), stageId) != g_favMvc2.end(); }
bool IsFavCustom(const std::string& id) { FavLoad(); return std::find(g_favCustom.begin(), g_favCustom.end(), id) != g_favCustom.end(); }
int FavGen() { return g_favGen; }

// Stages offered in this select (stage "plays" setting, customstage.h): MvC2 grid cells (0 = RANDOM, then
// 1 + stages::kList index) and the CUSTOM tab's list. A mode left with no stage at all shows them all.
// The custom stages in the MVC2 tab offered in this mode (the decoded MvC2 stages), as indexes into CustomStages().
int Mvc2TabCustom(int* out = nullptr, int max = 0) {
    const auto& all = CustomStages();
    int n = 0;
    for (size_t k = 0; k < all.size(); k++)
        if ((all[k].tabs & (1ull << customstage::kTabMvc2)) && !all[k].cycle) { if (out && n < max) out[n] = int(k); n++; }
    return n;
}
int StageCells(int* out) {
    const bool clash = selgame::HeroClash();
    int n = 0;
    out[n++] = 0;
    for (int i = 0; i < stages::kCount; i++)
        if (customstage::PlaysIn(customstage::BuiltinPlays(stages::kList[i].id), clash)) out[n++] = i + 1;
    // (TheSplitScreenGuy 2026-12-18: the decoded MvC2 stages sit in the MVC2 tab in place of the hidden built-in ones - only a
    // tab with nothing at all in it falls back to every built-in stage)
    if (n == 1 && !Mvc2TabCustom()) for (int i = 0; i < stages::kCount; i++) out[n++] = i + 1;
    return n;
}
int TabCells(int tab, int* out) {
    if (tab != kTabFav) return StageCells(out);
    int all[stages::kCount + 1];
    const int an = StageCells(all);
    int n = 0;
    for (int k = 1; k < an; k++) if (IsFavStage(stages::kList[all[k] - 1].id)) out[n++] = all[k];   // (no RANDOM)
    return n;
}
const std::vector<customstage::Entry>& CustomStages() {
    static std::vector<customstage::Entry> shown;
    static int gen = -1, mode = -1;
    const int g = customstage::ListGen(), m = selgame::HeroClash() ? 1 : 0;
    const auto& all = customstage::List();
    if (g != gen || m != mode) {
        gen = g; mode = m;
        shown.clear();
        for (const auto& e : all) if (customstage::PlaysIn(e.plays, m == 1)) shown.push_back(e);
        if (shown.empty()) shown = all;
    }
    return shown;
}
// The custom stages shown in one selector tab (a music game id: 1 X-MEN .. 6 PUNISHER, 7 CUSTOM; stage.json "tabs").
const std::vector<customstage::Entry>& TabStages(int tab) {
    static std::vector<customstage::Entry> shown;
    static int gen = -1, mode = -1, t = -1, fg = -1;
    const auto& all = CustomStages();
    const int g = customstage::ListGen(), m = selgame::HeroClash() ? 1 : 0;
    if (g != gen || m != mode || tab != t || (tab == kTabFav && fg != g_favGen)) {
        gen = g; mode = m; t = tab; fg = g_favGen;
        shown.clear();
        if (tab == kTabFav) {   // starred custom stages, in the order they were starred
            FavLoad();
            for (const auto& id : g_favCustom)
                for (const auto& e : all) if (e.id == id) { shown.push_back(e); break; }
        } else if (tab >= 0 && tab < kStageTabMax)   // (tab 0: custom stages under MVC2, after the game's own)
            for (const auto& e : all) if (e.tabs & (1ull << tab)) shown.push_back(e);
    }
    return shown;
}
// The stage selector's tabs in order: MVC2 (0), the collection's games that have stages here, CUSTOM (always).
int StageTabs(int* out) {
    uint64_t any = 0;
    for (const auto& e : CustomStages()) any |= e.tabs;
    int n = 0;
    out[n++] = kTabFav;   // FAVORITES first (always; says how to add one while it's empty)
    out[n++] = customstage::kTabMvc2;
    n += customstage::UserTabOrder(any, out + n);   // the game / user tabs in the saved order (TEST last of them)
    // (TheSplitScreenGuy 2026-12-19: hardcoded at the end - CUSTOM second to last, DANGER ROOM last, while a stage is in it)
    out[n++] = customstage::kTabCustom;
    if (any & (1ull << customstage::kTabDangerRoom)) out[n++] = customstage::kTabDangerRoom;
    return n;
}
const char* StageTabName(int tab) {
    return tab == kTabFav ? "* FAVORITES" : customstage::TabName(tab);
}

namespace {

// ---- The boss screen (vsel.h BossView) ----
void OpenBoss() {
    auto& b = g_s->boss;
    b.open = true;
    b.list = false;
    b.frames = 0;
    b.mover = -1;
    b.msg = nullptr;
    b.sel = kBossRows - 1;   // on START: one press goes on with the settings as they are
    for (int p = 0; p < 6; p++) { b.prev[p] = input::Connected(p) ? input::Word(p) : 0; b.hold[p] = 0; }
    if (!input::IniPath().empty()) {   // tests: party.ini [debug] bossSet = size,damage,meter,blocking (percent)
        wchar_t t[40] = {};
        GetPrivateProfileStringW(L"debug", L"bossSet", L"", t, 40, input::IniPath().c_str());
        int r = 0;
        for (const wchar_t* q = t; *q && r < selgame::kBossSetN; r++) {
            selgame::SetBossSet(r, _wtoi(q));
            while (*q && *q != L',') q++;
            if (*q) q++;
        }
    }
    Logf("boss: the boss screen is open (size %d, damage %d, meter %d, blocking %d, hypers %d, by %d, damage %d%%, back after %d s, health %d)", selgame::BossSet(0), selgame::BossSet(1), selgame::BossSet(2), selgame::BossSet(3), selgame::BossSet(4), selgame::BossSet(5), selgame::BossSet(6), selgame::BossSet(7), selgame::BossSet(8));
}
void BossDone(const char* who) {
    g_s->boss.open = false;
    g_s->boss.chosen = true;
    selgame::SaveBossSet();
    Logf("boss: %s: char 0x%02X, size %d, damage %d, meter %d, blocking %d, hypers %d, health %d", who, g_v[selgame::kBossRec].lockId, selgame::BossSet(0), selgame::BossSet(1), selgame::BossSet(2), selgame::BossSet(3), selgame::BossSet(4), selgame::BossSet(8));
}
// A preset on the boss screen: its settings, and the boss becomes its character and skin although its pick is already in the game: the real
// character goes into the record now and again at the match load, as for a character that is twice on a team (dupFix).
bool SwapBoss(const presets::Preset& pr) {
    VCursor& v = g_v[selgame::kBossRec];
    int x, y;
    if (!CellOf(pr.picks[0].ch, &x, &y)) return false;
    bool missing = false;
    for (int r = 0; r < selgame::kBossSetN; r++) selgame::SetBossSet(r, pr.boss[r]);
    const int was = v.lockId;
    v.colorSet = ColorOf(pr.picks[0], &missing);
    if (pr.picks[0].ch != was) {
        if (v.feedId < 0) v.feedId = was;
        v.lockId = pr.picks[0].ch;
        v.x = x; v.y = y;
        g_s->dupFix = true;
        if (v.fed)
            if (const uintptr_t rec = Record(selgame::kBossRec % 2, selgame::kBossRec / 2)) *Ptr<uint8_t>(rec + 0x6C0) = static_cast<uint8_t>(v.lockId);
    }
    Logf("boss: preset \"%s\": char 0x%02X -> 0x%02X, colour %d%s", pr.name.c_str(), was, v.lockId, v.colorSet, missing ? " (skin missing: built-in colour)" : "");
    return true;
}
void BossUpdate() {
    auto& b = g_s->boss;
    if (!b.open) return;
    b.frames++;
    static int wait = 12;   // frames without input (tests: party.ini [debug] bossWait)
    if (b.frames == 1) wait = input::IniPath().empty() ? 12 : (std::max)(12, (int)GetPrivateProfileIntW(L"debug", L"bossWait", 12, input::IniPath().c_str()));
    int leads[2] = {Lead(0), Lead(1)};
    if (leads[0] < 0 && leads[1] < 0)
        for (int p = 0; p < 6; p++) if (input::Connected(p)) { leads[0] = p; break; }
    if (leads[0] < 0 && leads[1] < 0 && g_s->nobody) { if (b.frames >= 45) BossDone("nobody to choose"); return; }
    for (int i = 0; i < 2; i++) {
        const int p = leads[i];
        if (p < 0 || (i == 1 && p == leads[0])) continue;
        const uint32_t w = input::Connected(p) ? input::Word(p) : 0, down = w & ~b.prev[p], raw = g_in[p].rawDown, dirs = w & kDirs;
        b.prev[p] = w;
        if (b.frames < wait) continue;   // the press that locked the last colour doesn't count
        bool fire = (down & kDirs) != 0;
        if (dirs) { if (++b.hold[p] > 18 && (b.hold[p] - 18) % 5 == 0) fire = true; }
        else b.hold[p] = 0;
        auto sound = [&](bool pick) { b.mover = p; sndrep::PlaySelectSound(i, pick ? sndrep::SelectSound::Pick : sndrep::SelectSound::Move); };
        auto say = [&](const char* s) { b.msg = s; b.msgTo = b.frames + 150; };
        const auto& list = presets::List(presets::kBossList);
        const int n = int(list.size());
        const int step = !fire ? 0 : (dirs & game::kUp) ? -1 : (dirs & game::kDown) ? 1 : 0;
        const bool left = fire && (dirs & game::kLeft), right = fire && (dirs & game::kRight);
        if (raw & (input::kPadX | input::kPadY)) {   // X the boss, Y the challengers (before the confirm: they are attack buttons)
            const bool boss = (raw & input::kPadX) != 0;
            if (b.list) continue;
            const int r = boss ? presets::Add(BossNowPreset()) : SaveChallengers();
            say(r > 0 ? (boss ? "BOSS SAVED AS A PRESET" : "CHALLENGERS SAVED AS A PRESET") : r == 0 ? "ALREADY SAVED" : "COULD NOT SAVE");
            sound(r > 0);
            Logf("boss: player %d saves the %s: %d", input::RealPlayer(p) + 1, boss ? "boss" : "challengers", r);
            continue;
        }
        if (!b.list && (raw & input::kPadB)) continue;   // (an attack button in most layouts: it confirmed)
        const bool a = (raw & input::kPadA) || (down & kAttack);
        if (b.list) {
            if ((raw & input::kPadB) || left || n == 0) { b.list = false; sound(false); return; }
            if (b.lsel >= n) b.lsel = n - 1;
            if (step) { b.lsel = (b.lsel + step + n) % n; sound(false); continue; }
            if (a) {
                const bool ok = SwapBoss(list[size_t(b.lsel)]);
                b.list = false;
                b.sel = kBossRows - 1;
                sound(ok);
                return;
            }
            continue;
        }
        if (step) { b.sel = (b.sel + step + kBossRows) % kBossRows; sound(false); continue; }
        if (b.sel == 0 && (a || right)) {
            if (n == 0) { say("NO BOSS PRESETS YET. PRESS X TO SAVE THIS BOSS"); sound(false); continue; }
            b.list = true;
            b.lsel = (std::max)(0, Boss().preset);
            sound(false);
            return;
        }
        if (b.sel >= 1 && b.sel <= selgame::kBossRowN && (a || left || right)) {
            selgame::StepBossSet(selgame::BossRowSet(b.sel - 1, selgame::BossSet(5)), left ? -1 : 1);
            sound(false);
            continue;
        }
        if (b.sel == kBossRows - 1 && a) {
            sound(true);
            char who[24];
            _snprintf_s(who, _TRUNCATE, "player %d", input::RealPlayer(p) + 1);
            BossDone(who);
            return;
        }
    }
}

void OpenStage(int side) {
    auto& g = g_s->stage;
    if (g.open || g_s->music.open || g_s->boss.open) return;
    if (selgame::BossClash() && !g_s->boss.chosen) { OpenBoss(); return; }   // the boss screen first
    if (g.chosen) { OpenMusic(); return; }   // stage done: the music next
    g.open = true;
    g.frames = 0;
    g.mover = -1;
    g.fpN = 0;   // (the floor panel starts closed)
    int mem = g_stageMem[selgame::TrainingLaunch() ? 1 : 0];
    g.sel = mem >= 0 && mem < kStageN ? mem : stages::IndexOf(stages::kTraining);
    // Tests: party.ini [debug] testStage = <stage id, decimal> puts the cursor on that stage (scripts then just confirm)
    if (!input::IniPath().empty()) {
        wchar_t tv[16] = {};
        GetPrivateProfileStringW(L"debug", L"testStage", L"", tv, 16, input::IniPath().c_str());
        int ts = tv[0] >= L'0' && tv[0] <= L'9' ? _wtoi(tv) : -1;   // (an empty "testStage=" is not stage 0)
        if (ts >= 0 && stages::IndexOf(ts) > 0) { g.sel = stages::IndexOf(ts); Logf("stage: [debug] testStage %02X", ts); }
    }
    // CUSTOM tab: the list is read again (the editor may have added stages); the cursor on the last one chosen
    customstage::RefreshList();
    const int mi = selgame::TrainingLaunch() ? 1 : 0;
    g.tab = g_stageTab[mi];
    g.csel = 0;
    g.msel = -1;
    g.mpend = mem == -2 && !g_customMem[mi].empty();   // (the last choice was a custom stage under MVC2)
    // Tests: party.ini [debug] testCustom = <custom stage id> opens on the CUSTOM tab with the cursor on it
    if (!input::IniPath().empty()) {
        wchar_t tc[64] = {};
        GetPrivateProfileStringW(L"debug", L"testCustom", L"", tc, 64, input::IniPath().c_str());
        if (tc[0]) { std::wstring w = tc; g.tab = music::kGameCustom; g_testTabPending = true; g_customMem[mi] = std::string(w.begin(), w.end()); Logf("stage: [debug] testCustom %s", g_customMem[mi].c_str()); }
    }
    for (int p = 0; p < 6; p++) { g.prev[p] = input::Connected(p) ? input::Word(p) : 0; g.hold[p] = 0; }
    Logf("stage: selector open (side %d finished last, cursor on %d, tab %s)", side + 1, g.sel, StageTabName(g.tab));
}

// RANDOM: any stage of the MVC2 tab offered in this mode except the Training ones - the game's own and (user
// 2026-12-18) the decoded MvC2 stages that replace them. *custom = the custom stage's id when one is picked ("" for
// an MvC2 stage); returns the MvC2 stage to load (a custom stage's base).
int RandomStage(std::string* custom = nullptr) {
    static uint32_t seed = GetTickCount() * 2654435761u;
    seed = seed * 1103515245u + 12345u;
    if (custom) custom->clear();
    int cells[kStageN], cn = StageCells(cells);
    int n = 0, ids[stages::kCount];
    for (int k = 1; k < cn; k++) if (stages::kList[cells[k] - 1].id != stages::kTraining) ids[n++] = stages::kList[cells[k] - 1].id;
    int cs[512], csn = custom ? (std::min)(Mvc2TabCustom(cs, 512), 512) : 0, m = 0;
    const auto& all = CustomStages();
    for (int k = 0; k < csn; k++) if (all[size_t(cs[k])].base != stages::kTraining) cs[m++] = cs[k];
    if (n + m > 0) {
        const int r = int((seed >> 16) % uint32_t(n + m));
        if (r < n) return ids[r];
        const auto& e = all[size_t(cs[r - n])];
        *custom = e.id;
        return stages::IndexOf(e.base) > 0 ? e.base : stages::kTraining;
    }
    for (int k = 1; k < cn; k++) ids[n++] = stages::kList[cells[k] - 1].id;   // only Training offered
    if (n == 0) for (const auto& i : stages::kList) if (i.id != stages::kTraining) ids[n++] = i.id;
    return ids[(seed >> 16) % uint32_t(n)];
}

}  // namespace

// Arcade random stages (TheSplitScreenGuy 2026-12-19). Pools: 0 = the MVC2 tab's rebuilt stages, 1 = every stage (MvC2, the
// other games', custom), 2 = the starred ones (none -> pool 0). Never: Danger Room (playlist) stages, test stages,
// the rebuilt Training stage. Offered-in filter as the selector's (Team Brawl = the Hero Clash list). A bag: every
// stage of the pool once before any comes again (a new bag never starts with the last one).
int ArcadeRandomStage(int pool, std::string* custom) {
    if (custom) custom->clear();
    static std::vector<std::string> bag;
    static std::string last;
    static int bagPool = -1, bagGen = -1;
    const auto& all = customstage::List();
    const bool clash = selgame::ArcadeBrawl();
    auto ok = [&](const customstage::Entry& e, int p) {
        if (e.cycle || e.noFloor || e.noArcade || !customstage::PlaysIn(e.plays, clash)) return false;   // (noFloor: collision boxes are off in Arcade, nothing to stand on)
        if (e.tabs & ((1ull << customstage::kTabDangerRoom) | (1ull << 9))) return false;   // DANGER ROOM, TEST tabs
        if (e.id.size() > 5 && e.id.compare(e.id.size() - 5, 5, "-test") == 0) return false;
        const bool mvc2 = (e.tabs & (1ull << customstage::kTabMvc2)) != 0;
        if (mvc2 && e.base == stages::kTraining) return false;   // the rebuilt Training stage
        if (p == 0) return mvc2;
        if (p == 2) return IsFavCustom(e.id);
        return true;
    };
    std::vector<std::string> ids;
    for (const auto& e : all) if (ok(e, pool)) ids.push_back(e.id);
    if (ids.empty() && pool == 2) { pool = 0; for (const auto& e : all) if (ok(e, 0)) ids.push_back(e.id); }
    if (ids.empty()) return -1;
    if (bagPool != pool || bagGen != customstage::ListGen()) { bag.clear(); bagPool = pool; bagGen = customstage::ListGen(); }
    bag.erase(std::remove_if(bag.begin(), bag.end(), [&](const std::string& s) { return std::find(ids.begin(), ids.end(), s) == ids.end(); }), bag.end());
    if (bag.empty()) {
        static uint32_t seed = GetTickCount() * 2654435761u;
        bag = ids;
        { int off = 0; for (const auto& e : all) off += e.noArcade; Logf("arcade: random stages: %d in the bag (%d stages say never in Arcade)", int(ids.size()), off); }
        for (size_t i = bag.size(); i > 1; i--) { seed = seed * 1103515245u + 12345u; std::swap(bag[i - 1], bag[(seed >> 16) % i]); }
        if (bag.size() > 1 && bag.back() == last) std::swap(bag.front(), bag.back());   // (taken from the back)
    }
    const std::string id = bag.back();
    bag.pop_back();
    last = id;
    for (const auto& e : all)
        if (e.id == id) {
            if (custom) *custom = id;
            return stages::IndexOf(e.base) > 0 ? e.base : stages::kTraining;
        }
    return -1;
}

// Arcade Order (future-work "Arcade: use the rebuilt MvC2 stages"): the MVC2 tab's rebuilt copy of built-in
// stage `base` (a "decoded-" id first), so the arcade's own stage order looks like Versus. False = none.
bool ArcadeRebuiltStage(int base, std::string* custom) {
    if (custom) custom->clear();
    const auto& all = customstage::List();
    const customstage::Entry* best = nullptr;
    for (const auto& e : all) {
        if (e.base != base || e.cycle || e.noArcade || !(e.tabs & (1ull << customstage::kTabMvc2))) continue;
        if (e.id.size() > 5 && e.id.compare(e.id.size() - 5, 5, "-test") == 0) continue;
        if (!best || (e.id.rfind("decoded-", 0) == 0 && best->id.rfind("decoded-", 0) != 0)) best = &e;
    }
    if (!best) return false;
    if (custom) *custom = best->id;
    return true;
}

namespace {

// Both teams' lead players steer one cursor; the first confirm (A, or an attack button) wins.
void StageUpdate() {
    auto& g = g_s->stage;
    if (!g.open) return;
    g.frames++;
    if (g.fpN > 1) g.fpFrames++;
    int leads[2] = {Lead(0), Lead(1)};
    if (leads[0] < 0 && leads[1] < 0)
        for (int p = 0; p < 6; p++) if (input::Connected(p)) { leads[0] = p; break; }
    // Nobody here to choose (an all-CPU game without a director pad): RANDOM after a short look.
    const bool nobody = leads[0] < 0 && leads[1] < 0 && g_s->nobody;
    if (nobody && g.frames >= 45) { g.sel = 0; leads[0] = -2; }
    for (int i = 0; i < 2; i++) {
        int p = leads[i];
        if (p == -2) {   // the automatic choice (as a confirm on the cursor's stage)
            g.open = false;
            g.chosen = true;
            std::string rc;
            int id = RandomStage(&rc);
            customstage::SetMatchStage(rc);
            customstage::SetStartFloor("", 0);
            g_s->forceStage = id;
            g_s->forceSince = GetTickCount();
            if (Instance() == HostCell()) g_lastStage = id;
            if (Instance() == HostCell() && SplitSelect()) g_splitStage = id;
            sndrep::PlaySelectSound(0, sndrep::SelectSound::Pick);
            Logf("stage: nobody to choose -> RANDOM, stage %02X %s (instance %d)", id, stages::Name(id), Instance());
            return;
        }
        if (p < 0 || (i == 1 && p == leads[0])) continue;
        uint32_t w = input::Connected(p) ? input::Word(p) : 0;
        uint32_t down = w & ~g.prev[p];
        g.prev[p] = w;
        uint32_t raw = g_in[p].rawDown;
        if (g.frames < 12) continue;   // the press that locked the last colour doesn't count
        uint32_t dirs = w & kDirs;
        bool fire = (down & kDirs) != 0;
        if (dirs) { if (++g.hold[p] > 18 && (g.hold[p] - 18) % 5 == 0) fire = true; }
        else g.hold[p] = 0;
        if (g.fpN <= 1 && (raw & input::kPadB) && selgame::BossClash()) {   // back to the boss screen
            g.open = false;
            g_s->boss.chosen = false;
            sndrep::PlaySelectSound(i, sndrep::SelectSound::Move);
            Logf("stage: player %d went back to the boss screen", input::RealPlayer(p) + 1);
            return;
        }
        const int mi = selgame::TrainingLaunch() ? 1 : 0;
        int tabs[kStageTabMax];
        const int nt = StageTabs(tabs);
        if (g_testTabPending && g.frames <= 300) {   // testCustom: the first tab that shows that stage
            for (const auto& e : CustomStages())
                if (e.id == g_customMem[mi]) {
                    for (int q = 0; q < nt; q++) if (tabs[q] != 0 && tabs[q] != kTabFav && (e.tabs & (1ull << tabs[q]))) { g.tab = tabs[q]; break; }
                    if (!(e.tabs & ~1ull) && (e.tabs & 1ull)) {   // only under MVC2: after the game's own stages
                        g.tab = 0;
                        const auto& ml = TabStages(0);
                        for (int k = 0; k < int(ml.size()); k++) if (ml[size_t(k)].id == e.id) g.msel = k;
                    }
                    g_testTabPending = false;
                    Logf("stage: [debug] testCustom in tab %s", StageTabName(g.tab));
                }
        }
        {   // a remembered tab that has no stages any more -> MVC2
            bool ok = false;
            for (int q = 0; q < nt; q++) ok |= tabs[q] == g.tab;
            if (!ok) g.tab = 0;
        }
        if (g.fpN <= 1 && (raw & input::kPadY) && selgame::HeroClash() && g.tab != customstage::kTabDangerRoom) {   // Hero Clash: platforms on / off (TheSplitScreenGuy 2026-12-13; not on the DANGER ROOM tab: its STAGES page has its own)
            if (PlatformsAlwaysHere()) continue;   // (its platforms stay on: the footer says ALWAYS ON)
            customstage::SetPlatformsOn(!customstage::PlatformsOn());
            g.mover = p;
            sndrep::PlaySelectSound(i, sndrep::SelectSound::Move);
            continue;
        }
        if (g.fpN <= 1 && (raw & (input::kPadLB | input::kPadRB))) {   // MVC2 / the games' tabs / CUSTOM
            int k = 0;
            for (int q = 0; q < nt; q++) if (tabs[q] == g.tab) k = q;
            g.tab = tabs[(k + ((raw & input::kPadRB) ? 1 : nt - 1)) % nt];
            g_stageTab[mi] = g.tab;
            g.csel = 0;
            g.msel = -1;
            const auto& nl = TabStages(g.tab);
            for (int q = 0; q < int(nl.size()); q++) if (nl[size_t(q)].id == g_customMem[mi]) g.csel = q;
            g.mover = p;
            sndrep::PlaySelectSound(i, sndrep::SelectSound::Move);
            Logf("stage: tab %s", StageTabName(g.tab));
            continue;
        }
        // floor < 0: a floor-break stage opens the floor panel first (-> false, nothing picked yet)
        auto pickCustom = [&](const customstage::Entry& e, int floor) {
            if (floor < 0 && e.floorN > 1) {
                const auto& tl = TabStages(g.tab);
                for (int k = 0; k < int(tl.size()); k++) if (tl[size_t(k)].id == e.id) { g.fpIdx = k; break; }
                g.fpN = e.floorN; g.fpSel = 0; g.fpTab = g.tab; g.fpFrames = 0;
                g.mover = p;
                sndrep::PlaySelectSound(i, sndrep::SelectSound::Move);
                Logf("stage: floor panel for \"%s\" (%d floors)", e.id.c_str(), e.floorN);
                return false;
            }
            g.mover = p;
            g.open = false;
            g.chosen = true;
            const int id = stages::IndexOf(e.base) > 0 ? e.base : stages::kTraining;
            g_customMem[mi] = e.id;
            customstage::SetMatchStage(e.id);
            customstage::SetStartFloor(e.id, floor > 0 ? floor : 0);
            g_s->forceStage = id;
            g_s->forceSince = GetTickCount();
            if (Instance() == HostCell()) g_lastStage = id;
            if (Instance() == HostCell() && SplitSelect()) g_splitStage = id;
            sndrep::PlaySelectSound(i, sndrep::SelectSound::Pick);
            Logf("stage: player %d chose custom stage \"%s\" (%s) on stage %02X %s (instance %d)", input::RealPlayer(p) + 1,
                 e.name.c_str(), e.id.c_str(), id, stages::Name(id), Instance());
            if (floor > 0) Logf("stage: starting on floor %d", floor + 1);
            return true;
        };
        if (g.fpN > 1) {   // the floor panel: left / right (up / down) moves, A picks, B goes back to the stages
            const auto& fl = TabStages(g.fpTab);
            if (g.fpIdx >= int(fl.size()) || fl[size_t(g.fpIdx)].floorN != g.fpN) { g.fpN = 0; continue; }   // (the list changed under it)
            if (fire && (dirs & (game::kLeft | game::kUp))) { g.fpSel = (g.fpSel + g.fpN - 1) % g.fpN; g.mover = p; sndrep::PlaySelectSound(i, sndrep::SelectSound::Move); }
            else if (fire && (dirs & (game::kRight | game::kDown))) { g.fpSel = (g.fpSel + 1) % g.fpN; g.mover = p; sndrep::PlaySelectSound(i, sndrep::SelectSound::Move); }
            if (raw & input::kPadB) { g.fpN = 0; g.mover = p; sndrep::PlaySelectSound(i, sndrep::SelectSound::Move); continue; }
            if ((raw & input::kPadY) && selgame::HeroClash() && g.fpTab != customstage::kTabDangerRoom) {   // platforms on / off here too (TheSplitScreenGuy 2026-12-21)
                if (PlatformsAlwaysHere()) continue;
                customstage::SetPlatformsOn(!customstage::PlatformsOn());
                g.mover = p;
                sndrep::PlaySelectSound(i, sndrep::SelectSound::Move);
                continue;
            }
            if (g.fpFrames > 10 && ((raw & input::kPadA) || (down & kAttack))) {
                const int fsel = g.fpSel;
                g.fpN = 0;
                pickCustom(fl[size_t(g.fpIdx)], fsel);
                return;
            }
            continue;
        }
        if (g.tab != 0 && g.tab != kTabFav) {   // a game's tab / CUSTOM: its custom stages in the same grid
            const auto& list = TabStages(g.tab);
            const int cn = int(list.size());
            if (cn > 0 && !g_customMem[mi].empty() && g.csel == 0 && g.frames <= 300)   // (the list is read in the background: it can arrive late)
                for (int k = 0; k < cn; k++) if (list[size_t(k)].id == g_customMem[mi]) g.csel = k;
            if (g.csel >= cn) g.csel = cn > 0 ? cn - 1 : 0;
            const int before = g.csel;
            if (fire && cn > 0) {
                int& c = g.csel;
                if (dirs & game::kLeft) c = (c - 1 + cn) % cn;
                if (dirs & game::kRight) c = (c + 1) % cn;
                if (dirs & game::kUp) c = StageRowStep(c, cn, false);
                if (dirs & game::kDown) c = StageRowStep(c, cn, true);
            }
            if (g.csel != before) { g.mover = p; sndrep::PlaySelectSound(i, sndrep::SelectSound::Move); }
            if (cn > 0 && (raw & input::kPadX)) {   // X: star / unstar (before the attack-button confirm: X is one)
                FavToggle(-1, list[size_t(g.csel)].id);
                g.mover = p;
                sndrep::PlaySelectSound(i, sndrep::SelectSound::Move);
                continue;
            }
            if (cn > 0 && ((raw & input::kPadA) || (down & kAttack))) {
                pickCustom(list[size_t(g.csel)], -1);
                return;
            }
            continue;
        }
        // MVC2 and FAVORITES: the game's own stages, then custom ones, in one grid (paged by 18 when it grows past a
        // page). FAVORITES keeps its own cursor (fsel / fmsel), so it doesn't move the MVC2 tab's.
        const bool fav = g.tab == kTabFav;
        int& s = fav ? g.fsel : g.sel;
        int& ms = fav ? g.fmsel : g.msel;
        const int before = s, beforeM = ms;
        int cells[kStageN], cn = TabCells(g.tab, cells), pos = 0;   // only the stages offered in this mode, packed
        const auto& ml = TabStages(g.tab);
        const int mn = int(ml.size()), total = cn + mn;
        if (total == 0) continue;   // FAVORITES with nothing starred yet
        if (!fav && g.mpend && g.frames <= 300)
            for (int k = 0; k < mn; k++) if (ml[size_t(k)].id == g_customMem[mi]) { ms = k; g.mpend = false; }
        if (ms >= mn) ms = mn - 1;
        for (int k = 0; k < cn; k++) if (cells[k] == s) pos = k;
        if (ms >= 0) pos = cn + ms;
        if (fire) {
            if (dirs & game::kLeft) pos = (pos - 1 + total) % total;
            if (dirs & game::kRight) pos = (pos + 1) % total;
            if (dirs & game::kUp) pos = StageRowStep(pos, total, false);
            if (dirs & game::kDown) pos = StageRowStep(pos, total, true);
        }
        if (pos < cn) { s = cells[pos]; ms = -1; } else ms = pos - cn;
        if ((s != before && before >= 0) || ms != beforeM) { g.mover = p; g.mpend = false; sndrep::PlaySelectSound(i, sndrep::SelectSound::Move); }
        if (raw & input::kPadX) {   // X: star / unstar the highlighted stage (not RANDOM)
            if (ms >= 0) FavToggle(-1, ml[size_t(ms)].id);
            else if (s > 0) FavToggle(stages::kList[s - 1].id, "");
            g.mover = p;
            sndrep::PlaySelectSound(i, sndrep::SelectSound::Move);
            continue;
        }
        if (ms >= 0 && ((raw & input::kPadA) || (down & kAttack))) {
            if (!fav) g_stageMem[mi] = -2;   // (-2: a custom stage under MVC2 - reopens on it: OpenStage mpend)
            pickCustom(ml[size_t(ms)], -1);
            return;
        }
        if ((raw & input::kPadA) || (down & kAttack)) {
            g.mover = p;
            g.open = false;
            g.chosen = true;
            std::string rc;   // (RANDOM may land on a decoded MvC2 stage of the MVC2 tab)
            int id = s == 0 ? RandomStage(&rc) : stages::kList[s - 1].id;
            customstage::SetMatchStage(rc);   // "" = an MvC2 stage: no custom one
            customstage::SetStartFloor("", 0);
            g_stageMem[selgame::TrainingLaunch() ? 1 : 0] = s;
            g_s->forceStage = id;
            g_s->forceSince = GetTickCount();
            if (Instance() == HostCell()) g_lastStage = id;
            if (Instance() == HostCell() && SplitSelect()) g_splitStage = id;
            sndrep::PlaySelectSound(i, sndrep::SelectSound::Pick);
            Logf("stage: player %d chose %s -> stage %02X %s (instance %d)", input::RealPlayer(p) + 1,
                 s == 0 ? "RANDOM" : "a stage", id, stages::Name(id), Instance());
            return;
        }
    }
}

// STAGE DEFAULT on a custom stage = the track set for it in the editor (stage.json "music"; TheSplitScreenGuy 2026-12-05).
int StageMusic(int entry) {
    if (entry != music::kDefault) return entry;
    const std::string mm = customstage::MatchMusic();
    if (mm.empty()) return entry;
    const auto& tr = music::Tracks();
    for (int i = 0; i < int(tr.size()); i++) if (tr[size_t(i)].file == mm) return i;
    Logf("music: custom stage track %s not found - the base stage's music", mm.c_str());
    return entry;
}
// Music list: up / down one row (held = repeat, wraps), left / right a page of kMusicPage rows; A / attack
// confirms, B goes back to the stage selector.
constexpr int kMusicPage = 8;
void MusicUpdate() {
    auto& m = g_s->music;
    if (!m.open) return;
    if (m.dr) { DrUpdate(); return; }
    m.frames++;
    auto e = music::Entries(m.tab);
    int n = int(e.size());
    if (m.sel >= n) m.sel = n - 1;
    int leads[2] = {Lead(0), Lead(1)};
    if (leads[0] < 0 && leads[1] < 0)
        for (int p = 0; p < 6; p++) if (input::Connected(p)) { leads[0] = p; break; }
    if (leads[0] < 0 && leads[1] < 0 && g_s->nobody) {   // nobody to choose: the highlighted (last chosen) music
        if (m.frames < 45 || n <= 0) return;
        m.open = false;
        m.chosen = true;
        g_musicRow = e[size_t(m.sel)];
        music::Choose(StageMusic(e[size_t(m.sel)]));
        Logf("music: nobody to choose -> %s", music::EntryName(e[size_t(m.sel)]).c_str());
        return;
    }
    for (int i = 0; i < 2; i++) {
        int p = leads[i];
        if (p < 0 || (i == 1 && p == leads[0])) continue;
        uint32_t w = input::Connected(p) ? input::Word(p) : 0;
        uint32_t down = w & ~m.prev[p];
        m.prev[p] = w;
        uint32_t raw = g_in[p].rawDown;
        if (m.frames < 12) continue;   // the press that confirmed the stage doesn't count
        uint32_t dirs = w & kDirs;
        bool fire = (down & kDirs) != 0;
        if (dirs) { if (++m.hold[p] > 18 && (m.hold[p] - 18) % 4 == 0) fire = true; }
        else m.hold[p] = 0;
        int& s = m.sel;
        const int before = s;
        if (fire) {
            if (dirs & game::kUp) s = (s - 1 + n) % n;
            if (dirs & game::kDown) s = (s + 1) % n;
            if (dirs & game::kLeft) s = (std::max)(0, s - kMusicPage);
            if (dirs & game::kRight) s = (std::min)(n - 1, s + kMusicPage);
        }
        if (raw & input::kPadX) {   // X: star / unstar the highlighted song (TheSplitScreenGuy 2026-12-18; X is an attack button: before the confirm)
            const int ent = n > 0 ? e[size_t(s)] : -1;
            if (ent >= 0) {
                music::ToggleFavorite(ent);
                if (m.tab == music::kTabFav) {   // the FAVORITES list changed under the cursor
                    e = music::Entries(m.tab);
                    n = int(e.size());
                    if (s >= n) s = n - 1;
                }
                m.mover = p;
                sndrep::PlaySelectSound(i, sndrep::SelectSound::Move);
            }
            continue;
        }
        if (raw & (input::kPadLB | input::kPadRB)) {   // the tabs (FAVORITES, MVC2, the collection's other games, CUSTOM)
            int tabs[music::kSelectorTabs];
            const int nt = music::SelectorTabs(tabs);
            int k = 0;
            for (int q = 0; q < nt; q++) if (tabs[q] == m.tab) k = q;
            if (nt > 1) {
                m.tab = tabs[(k + ((raw & input::kPadRB) ? 1 : nt - 1)) % nt];
                e = music::Entries(m.tab);
                n = int(e.size());
                s = 0;
                for (int q = 0; q < n; q++) if (e[size_t(q)] == music::Chosen()) s = q;
                m.mover = p;
                sndrep::PlaySelectSound(i, sndrep::SelectSound::Move);
                Logf("music: tab %s", music::TabName(m.tab));
                continue;
            }
        }
        if (s != before) { m.mover = p; sndrep::PlaySelectSound(i, sndrep::SelectSound::Move); }
        if (raw & input::kPadB) {   // back to the stage selector (it opens again on the last stage)
            m.open = false;
            g_s->stage.chosen = false;
            g_s->forceStage = -1;
            if (Instance() == HostCell() && SplitSelect()) g_splitStage = -1;
            sndrep::PlaySelectSound(i, sndrep::SelectSound::Move);
            Logf("music: player %d went back to the stage selector", input::RealPlayer(p) + 1);
            return;
        }
        if ((raw & input::kPadA) || (down & kAttack)) {
            m.mover = p;
            m.open = false;
            m.chosen = true;
            g_musicRow = e[size_t(s)];
            g_musicTab = m.tab;
            music::Choose(StageMusic(e[size_t(s)]));
            sndrep::PlaySelectSound(i, sndrep::SelectSound::Pick);
            Logf("music: player %d chose %s", input::RealPlayer(p) + 1, music::EntryName(e[size_t(s)]).c_str());
            return;
        }
    }
}

// The chosen stage goes into S+0x6D04 every frame from the end of the select (its sub-stage 4 first step,
// FUN_14062CB70, draws the game's own random stage) through the versus game's start until its match loader
// (FUN_14060C370(1) via table 0x140A6AA80, versus sub-stage 3 / [4] 0) has read it; it stops once the fight
// loop runs.
void ForceStage() {
    int id = g_s->forceStage;
    if (id < 0) return;
    __try {
        uintptr_t st = State_();
        uint8_t* mb = *Ptr<uint8_t*>(game::kModePtr);
        if (!st || !mb) return;
        if (GetTickCount() - g_s->forceSince > 120000) {
            Logf("stage: forcing stage %02X timed out (mode %02X-%02X-%02X-%02X)", id, mb[1], mb[2], mb[3], mb[4]);
            g_s->forceStage = -1;
            return;
        }
        if (mb[1] != 1) return;
        const bool selEnd = mb[2] == 1 && mb[3] >= 4;
        // Versus game (FUN_14060E170): [3] 0 copy picks, 1, 2, then 3 with [4] 0 = loader, 1 = round init,
        // 2 = fight loop (seen live: the victory screen is 02-01-02-04-01-14).
        const bool vsStart = mb[2] == 2 && (mb[3] < 3 || (mb[3] == 3 && mb[4] < 2));
        if (selEnd || vsStart) {
            uint8_t& b = *Ptr<uint8_t>(st + kStageOff);
            if (b != id) {
                Logf("stage: S+0x6D04 %02X -> %02X (mode %02X-%02X-%02X-%02X)", b, id, mb[1], mb[2], mb[3], mb[4]);
                b = static_cast<uint8_t>(id);
            }
        } else if (mb[2] == 2) {
            Logf("stage: match on stage %02X %s (S+0x6D04 = %02X, mode %02X-%02X-%02X-%02X)", id, stages::Name(id),
                 *Ptr<uint8_t>(st + kStageOff), mb[1], mb[2], mb[3], mb[4]);
            g_s->forceStage = -1;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_s->forceStage = -1;
    }
}

// The lead player's input while the panel is open (instead of the character grid).
void PanelInput(int side, int p, uint32_t w, uint32_t down, bool fire) {
    Team& t = g_team[side];
    uint32_t raw = g_in[p].rawDown;
    // Hero Clash tabs: LB / RB switch the preset size (wrapping); with one tab LB still closes.
    int tabs[3], nTabs = Tabs(side, tabs);
    if (nTabs > 1 && (raw & (input::kPadLB | input::kPadRB))) {
        TabSize(side);   // clamps panelTab to the tabs offered now
        t.panelTab = (t.panelTab + ((raw & input::kPadRB) ? 1 : nTabs - 1)) % nTabs;
        t.panelSel = 0;
        sndrep::PlaySelectSound(side, sndrep::SelectSound::Move);
        Logf("presets: player %d -> %d-hero presets (side %d)", input::RealPlayer(p) + 1, tabs[t.panelTab], side + 1);
        return;
    }
    const int size = TabSize(side);
    const auto& list = presets::List(PanelList(side));
    const int n = int(list.size());
    if (raw & (input::kPadB | (nTabs > 1 ? 0u : input::kPadLB))) {
        t.panelOpen = false;
        sndrep::PlaySelectSound(side, sndrep::SelectSound::Move);
        Logf("presets: player %d closed the panel (side %d)", input::RealPlayer(p) + 1, side + 1);
        return;
    }
    if (n == 0) return;
    int& s = t.panelSel;
    const int before = s;
    if (fire) {
        if (w & game::kUp) s = (s - 1 + n) % n;
        if (w & game::kDown) s = (s + 1) % n;
        if (w & game::kLeft) s = (std::max)(0, s - 4);
        if (w & game::kRight) s = (std::min)(n - 1, s + 4);
    }
    if (s >= n) s = n - 1;
    if (s != before) sndrep::PlaySelectSound(side, sndrep::SelectSound::Move);
    (void)down;
    if (raw & input::kPadA) {
        const presets::Preset& pr = list[size_t(s)];
        bool ok = selgame::BossClash() ? LoadBossClash(side, pr)
                : size == 1 && g_size[side] > 1 ? LoadSingle(side, p, pr)
                : size > g_size[side]           ? LoadWhole(side, pr)
                                                : LoadPreset(side, pr);
        if (ok) {
            t.panelOpen = false;
            sndrep::PlaySelectSound(side, sndrep::SelectSound::Pick);
            Logf("presets: player %d loaded \"%s\" (side %d)", input::RealPlayer(p) + 1, list[size_t(s)].name.c_str(), side + 1);
        }
    }
}

// Save-as-preset button: Y, or X for a team whose picks were made by a player of the other team (one player
// alone, CPU team, Hero Clash bots): both teams' prompts are that player's, and Y saved both at once (user
// 2026-11-24). A slot's picker stays set after the select's character step.
bool SaveWithX(int side) {
    for (int s = 0; s < 3; s++) {
        if (Filler(side, s)) continue;
        int p = g_v[Owner(side, s)].picker;
        if (p >= 0 && p % 2 != side) return true;
    }
    return false;
}
uint32_t SaveButton(int side) { return SaveWithX(side) ? input::kPadX : input::kPadY; }

void UpdateTeam(int side) {
    Team& t = g_team[side];
    AssignPickers(side);
    bool any = false;
    for (int s = 0; s < 3; s++) any |= g_v[Owner(side, s)].active;
    if (!any && !g_s->preset) { t.phase = Phase::None; return; }   // a preset select runs without players too
    // A team of random-pick CPU fighters goes in the game's own order, as a team nobody joined: after the
    // other team, if that one has players (the game takes a lone player's team first); two CPU teams: team 1
    // first.
    if (t.phase == Phase::None && AllBots(side) && g_team[side ^ 1].phase != Phase::Done) {
        AssignPickers(side ^ 1);   // the other side's bot flags may not be set yet this step
        if (!AllBots(side ^ 1) || side == 1) return;
    }
    if (t.phase == Phase::None) t.phase = Phase::Chars;
    // "?" box hover (TheSplitScreenGuy 2026-11-25): the slot's preview runs through random characters (just a show - the
    // pick is drawn when locked), each change with the cursor-move sound, like moving over the grid.
    constexpr int kCycleFrames = 7;
    for (int s = 0; s < 3; s++) {
        VCursor& v = g_v[Owner(side, s)];
        if (t.phase != Phase::Chars || v.bot || v.state != State::Browse || !RandomCell(v.x, v.y)) {
            v.cycleId = -1; v.cycleTimer = 0;
            continue;
        }
        if (v.cycleTimer++ % kCycleFrames) continue;
        int id = v.cycleId;
        for (int k = 0; k < 4 && id == v.cycleId; k++) id = RandomChar();
        v.cycleId = id;
        if (v.cycleTimer > 1) sndrep::PlaySelectSound(side, sndrep::SelectSound::Move);   // the step onto "?" made its own
    }
    // CPU fighters choose by themselves: the cursor goes to a random character, then locks it with a random
    // assist type and skin (built-in colours and the character's skins), each slot a little after the last.
    if (t.phase == Phase::Chars)
        for (int s = 0; s < 3; s++) {
            VCursor& v = g_v[Owner(side, s)];
            if (!v.bot || v.state != State::Browse) continue;
            const int lockAt = 40 + s * 18;
            if (++v.botTimer == 12) {
                int x = 0, y = 0;
                RandomChar(&x, &y);
                v.x = x; v.y = y;
                sndrep::PlaySelectSound(side, sndrep::SelectSound::Move);
            } else if (v.botTimer >= lockAt) {
                v.state = State::Locked;
                v.lockId = CellId(v.x, v.y);
                if (v.lockId < 0) v.lockId = RandomChar(&v.x, &v.y);
                TestChar(side, s, &v.lockId);
                v.menu = v.lockAssist = int(Rand() % 3);
                v.colorSet = int(Rand() % uint32_t(skins::kBuiltIn + skins::Count(v.lockId)));
                TestColor(side, s, &v.colorSet);
                v.rndSkin = false;
                sndrep::PlaySelectSound(side, sndrep::SelectSound::Pick);
                Logf("select: CPU side %d slot %d picked char 0x%02X assist %c colour %d", side + 1, s + 1, v.lockId,
                     "abg"[v.lockAssist], v.colorSet);
            }
        }
    // Presets: panel slide-out, and Y = save once the team has locked everything (until the select ends,
    // i.e. the VERSUS screen).
    t.slide = t.panelOpen ? (std::min)(1.f, t.slide + 0.16f) : (std::max)(0.f, t.slide - 0.22f);
    if (t.panelOpen && !PanelAllowed(side)) t.panelOpen = false;
    if (t.saveMsg == 3 && t.saveTimer > 0 && --t.saveTimer == 0) t.saveMsg = 0;   // a failure: prompt again later
    if (t.phase == Phase::Commit || t.phase == Phase::Done) {
        if (!g_s->preset && !selgame::BossClash() && (t.saveMsg == 0 || t.saveMsg == 3) && !t.saveTimer)
            for (int p = 0; p < 6; p++) {
                if (!input::Connected(p) || !(g_in[p].rawDown & SaveButton(side))) continue;
                // The stage selector's own buttons aren't a save (TheSplitScreenGuy 2026-12-16): X stars a stage, Y switches
                // Hero Clash platforms. (Saving still works there with the other button, and before / after it.)
                if (g_s->stage.open && (SaveButton(side) == input::kPadX || selgame::HeroClash())) continue;
                if (g_s->music.open && !g_s->music.dr && SaveButton(side) == input::kPadX) continue;   // X stars a song there
                bool runs = false;
                for (int s = 0; s < 3; s++) runs |= g_v[Owner(side, s)].picker == p;
                if (!runs) continue;
                Logf("presets: player %d saves side %d's team", input::RealPlayer(p) + 1, side + 1);
                SaveTeam(side);
                break;
            }
        return;
    }
    if (t.phase == Phase::Chars)           // fillers get their character once the real slots are locked
        for (int s = 0; s < 3; s++)
            if (Filler(side, s)) { g_v[Owner(side, s)].state = State::Browse; g_v[Owner(side, s)].lockId = -1; }

    // Each connected player on this side, or from the other side running this team's slots, acts on the
    // slot they steer. (Not while this team waits for the stage selector: its colours stay locked.)
    const bool stageWait = (g_s->stage.open || g_s->stage.waiting || g_s->music.open || g_s->boss.open) && t.phase == Phase::Colors;
    for (int p = 0; p < 6 && !stageWait; p++) {
        if (!input::Connected(p) || g_s->preset) continue;
        if (p % 2 != side) {
            bool runs = false;
            for (int s = 0; s < 3; s++) runs |= g_v[Owner(side, s)].picker == p;
            if (!runs) continue;
        }
        PlayerIn& in = g_in[p];
        uint32_t w = input::Word(p);
        // The lead's LB opens the presets panel: whatever the button layout maps it to (A1 = back by
        // default) doesn't reach the grid while the panel can open.
        const bool lead = p == Lead(side) && PanelAllowed(side);
        if (lead) w &= ~input::PadBits(p, input::kPadLB);
        uint32_t down = w & ~in.prev;
        in.prev = w;
        uint32_t dirs = w & kDirs;
        bool fire = (down & kDirs) != 0;
        if (dirs) { if (++in.holdFrames > 18 && (in.holdFrames - 18) % 6 == 0) fire = true; }
        else in.holdFrames = 0;
        if (lead) {
            if (t.panelOpen) { PanelInput(side, p, w, down, fire); continue; }
            if (in.rawDown & input::kPadLB) {
                t.panelOpen = true;
                int n = int(presets::List(PanelList(side)).size());
                if (t.panelSel >= n) t.panelSel = n > 0 ? n - 1 : 0;
                sndrep::PlaySelectSound(side, sndrep::SelectSound::Move);
                Logf("presets: player %d opened the panel (side %d, %d presets for %d fighters)", input::RealPlayer(p) + 1,
                     side + 1, n, TabSize(side));
                continue;
            }
        }

        if (t.phase == Phase::Chars) {
            int s = ActiveSlotOf(side, p);
            if (s < 0) continue;
            VCursor& v = g_v[Owner(side, s)];
            if (v.state == State::Browse) {
                if (fire) {
                    int ox = v.x, oy = v.y;
                    if (dirs & game::kLeft) Step(v, -1, 0, side);
                    if (dirs & game::kRight) Step(v, 1, 0, side);
                    if (dirs & game::kUp) Step(v, 0, -1, side);
                    if (dirs & game::kDown) Step(v, 0, 1, side);
                    if (v.x != ox || v.y != oy) sndrep::PlaySelectSound(side, sndrep::SelectSound::Move);
                }
                // Teammates may take the same character (ComputeFeedIds enters it past MvC2's own check).
                if ((down & kAttack) && SelectableFor(side, v.x, v.y) && !RandomCell(v.x, v.y) &&
                    ArcadeRefuses(side, s, CellId(v.x, v.y))) {
                    sndrep::PlaySelectSound(side, sndrep::SelectSound::Move);   // Arcade: the team has them already
                } else if ((down & kAttack) && SelectableFor(side, v.x, v.y)) {
                    v.state = State::Locked;
                    const bool rnd = RandomCell(v.x, v.y);   // "?" box: a random character (the cursor stays on "?")
                    v.lockId = rnd ? RandomChar() : CellId(v.x, v.y);
                    TestChar(side, s, &v.lockId);
                    v.menu = DefaultAssist(v.lockId);
                    sndrep::PlaySelectSound(side, sndrep::SelectSound::Pick);
                    Logf("select: player %d locked char 0x%02X at (%d,%d)%s for slot %d (side %d)", input::RealPlayer(p) + 1, v.lockId,
                         v.x, v.y, rnd ? " (random box)" : "", s + 1, side + 1);
                    // A player steering a further slot continues from here.
                    int next = ActiveSlotOf(side, p);
                    if (next >= 0 && next != s && g_v[Owner(side, next)].state == State::Browse) {
                        g_v[Owner(side, next)].x = v.x; g_v[Owner(side, next)].y = v.y;
                    }
                }
            } else if (down & kBack) {
                v.state = State::Browse;
                v.fromPreset = false;
                Logf("select: player %d unlocked slot %d (side %d)", input::RealPlayer(p) + 1, s + 1, side + 1);
            }
        }
        // Assist phase: the turn player's input goes straight to the game's own assist menu (SideWord).
        if (t.phase == Phase::Colors) {
            // Skin list: each player only steers their own slot(s). Built-in colours first, then the
            // character's skins. Up/down: one row (held = repeat, wraps); left/right: a page; right
            // stick: fast scroll (held = every 4 frames, no wrap).
            int s = ColorSlotOf(side, p);
            if (s < 0) continue;
            VCursor& v = g_v[Owner(side, s)];
            int rs = input::RightStickY(p);
            if (rs) ++in.stickFrames; else in.stickFrames = 0;
            if (!v.colorLocked) {
                // Rows: 0 = RANDOM (TheSplitScreenGuy 2026-11-25), then colour set row - 1 (built-ins, then skins).
                int total = skins::kBuiltIn + skins::Count(v.lockId);
                if (v.colorSet >= total) v.colorSet = 0;
                const int rows = total + 1;
                int c = v.rndSkin ? 0 : v.colorSet + 1;
                const int before = c;
                if (fire) {
                    if (dirs & game::kUp) c = (c - 1 + rows) % rows;
                    if (dirs & game::kDown) c = (c + 1) % rows;
                    if (dirs & game::kLeft) c = (std::max)(0, c - kSkinPage);
                    if (dirs & game::kRight) c = (std::min)(rows - 1, c + kSkinPage);
                }
                if (rs && (in.stickFrames == 1 || (in.stickFrames > 10 && in.stickFrames % 4 == 0)))
                    c = (std::max)(0, (std::min)(rows - 1, c + rs));
                v.rndSkin = c == 0;
                if (c > 0) v.colorSet = c - 1;
                if (c != before) {
                    sndrep::PlaySelectSound(side, sndrep::SelectSound::Move);
                    if (c > 0 && skins::IsGenerated(v.lockId, v.colorSet)) skins::Reroll(v.lockId);   // RANDOM COLOURS: new ones
                }
                if ((down & kAttack) && !v.rndSkin && ArcadeColorTaken(side, s, v.colorSet)) {
                    sndrep::PlaySelectSound(side, sndrep::SelectSound::Move);   // Arcade: a teammate has this one
                } else if (down & kAttack) {
                    if (v.rndSkin) {   // RANDOM: any colour / skin of the character, shown once locked
                        v.colorSet = int(Rand() % uint32_t(total));
                        for (int k = 0; k < total && ArcadeColorTaken(side, s, v.colorSet); k++)   // (Arcade: a free one)
                            v.colorSet = (v.colorSet + 1) % total;
                        v.rndSkin = false;
                    }
                    v.colorLocked = true;
                    sndrep::PlaySelectSound(side, sndrep::SelectSound::Pick);
                    Logf("select: player %d locked colour %d for slot %d (side %d)", input::RealPlayer(p) + 1, v.colorSet, s + 1, side + 1);
                }
            } else if (down & kBack) {
                v.colorLocked = false;
                Logf("select: player %d unlocked colour of slot %d (side %d)", input::RealPlayer(p) + 1, s + 1, side + 1);
            }
        }
    }
    if (t.phase == Phase::Colors) {
        bool all = true;
        for (int s = 0; s < 3; s++) {
            VCursor& v = g_v[Owner(side, s)];
            if (v.bot) v.colorLocked = true;   // (a controller lost in this step: the CPU took over and nobody could lock it)
            all &= v.colorLocked;
        }
        // "Free Select" only (TheSplitScreenGuy 2026-12-30): the other team's speed menu first, then the stage (one press answered both)
        if (all && StageWanted(side) && SpeedPending(side ^ 1)) {
            if (!t.speedWait) Logf("stage: the selector waits for side %d's game speed (instance %d)", (side ^ 1) + 1, Instance());
            t.speedWait = true;
            return;
        }
        t.speedWait = false;
        if (all && StageWanted(side)) {   // last team: the held confirm waits for the stage
            if (!SplitSelect() || Instance() == HostCell()) { OpenStage(side); return; }
            if (g_splitStage < 0 || !g_states[HostCell()].music.chosen || PairsWait()) {   // another Simultaneous cell: wait for the choosing cell
                if (!g_s->stage.waiting) Logf("stage: cell %d waits for cell %d's stage and music", Instance() + 1, HostCell() + 1);
                g_s->stage.waiting = true;
                return;
            }
            g_s->stage.waiting = false;
            g_s->stage.chosen = true;
            g_s->forceStage = g_splitStage;
            g_s->forceSince = GetTickCount();
            Logf("stage: cell %d uses cell %d's stage %02X", Instance() + 1, HostCell() + 1, g_splitStage);
        }
        if (all && SplitSelect() && Instance() == HostCell() && g_s->stage.chosen && !PicksAhead(side ^ 1)) {   // the choosing cell, all done
            if (PairsWait()) {
                if (!g_s->stage.waiting) Logf("stage: cell %d is ready, waits for the other pairs", Instance() + 1);
                g_s->stage.waiting = true;
                return;
            }
            g_s->stage.waiting = false;
        }
        if (all) {
            t.phase = Phase::Commit;
            g_f[side].st = F::Confirm; g_f[side].timer = 0;   // release the held last confirm
            Logf("select: side %d colours locked, entering the last pick", side + 1);
        }
        return;
    }

    // Phase transitions: once all three characters are locked, assist turns run in slot order, which is
    // also the order the game takes picks, so each turn is entered for real by the game's menu.
    bool allLocked = true;
    for (int s = 0; s < 3; s++) allLocked &= Filler(side, s) || g_v[Owner(side, s)].state != State::Browse;
    if (t.phase == Phase::Chars && allLocked) {
        AssignFillers(side);
        ComputeFeedIds(side);
        t.phase = Phase::Assist;
        Logf("select: side %d characters locked, assist turns start", side + 1);
    }
    if (t.phase == Phase::Assist && g_f[side].st == F::Held) {
        t.phase = Phase::Colors;
        t.turn = -1;
        for (int s = 0; s < 3; s++) {
            g_v[Owner(side, s)].state = State::Locked;
            g_v[Owner(side, s)].rndSkin = false;
            // fillers keep the first colour; a loaded preset its own; a CPU fighter its random one
            g_v[Owner(side, s)].colorLocked = Filler(side, s) || g_s->preset || t.loaded || g_v[Owner(side, s)].bot ||
                                              g_v[Owner(side, s)].fromPreset;
        }
        ArcadeSpreadColors(side);   // Arcade: the same character twice starts on (or keeps) different colours
        return;
    }
    if (t.phase == Phase::Assist) {
        uintptr_t st = State_();
        int count = st ? *Ptr<uint8_t>(st + game::kPickCount + side * game::kSideBlockStride) : 0;
        t.turn = count < 3 ? count : -1;
        for (int s = 0; s < 3; s++) {
            VCursor& v = g_v[Owner(side, s)];
            v.state = (s == t.turn) ? State::Menu : State::Locked;
        }
    }
}

// ---- Feeder: drives one side's real cursor through a locked pick ----------------------------------
// (state declared above UpdateTeam)

constexpr int kAutoFirst = 16, kAutoEvery = 10;   // auto assist confirms: first press after / repeat every (frames)
uint32_t Feed(int side, int pick, VCursor& v, int player) {
    Feeder& f = g_f[side];
    g_lastFeed[side] = g_stepNo;
    if (f.pick != pick || f.player != player) { f = Feeder{}; f.pick = pick; f.player = player; f.st = F::Position; }
    uintptr_t st = State_();
    uintptr_t rec = Record(side, pick);
    if (!st || !rec) return 0;
    f.timer++;
    switch (f.st) {
    case F::Position: {
        // Put the real cursor next to the target, then step onto it (the game only recomputes the hovered
        // character on a move).
        // The entered character's cell (a duplicate: its placeholder's; the "?" box: the drawn character's).
        int tx = v.x, ty = v.y;
        CellOf(FeedId(v), &tx, &ty);
        int fromX = tx > 0 ? tx - 1 : tx + 1;
        *Ptr<uint8_t>(st + game::kCursorX + side) = static_cast<uint8_t>(fromX);
        *Ptr<uint8_t>(st + game::kCursorY + side) = static_cast<uint8_t>(ty);
        f.dir = tx > 0 ? game::kRight : game::kLeft;
        f.st = F::Settle; f.timer = 0;
        return 0;
    }
    case F::Settle: {
        if (f.timer <= 3) return f.dir;
        const int want = FeedId(v);
        // Faster select (TheSplitScreenGuy 2026-11-24): go on as soon as the hovered character is the target.
        // The cursor must also be on the target's cell (2026-12-29: a CPU's first pick, Ryu = id 0, matched the record before the
        // select had filled it in; the game then put its cursor back on its start cell and took Ruby Heart).
        int tx = v.x, ty = v.y;
        CellOf(want, &tx, &ty);
        const bool there = *Ptr<uint8_t>(st + game::kCursorX + side) == uint8_t(tx) && *Ptr<uint8_t>(st + game::kCursorY + side) == uint8_t(ty);
        const bool ready = *Ptr<uint8_t>(rec + game::kRecCharId) == want && (there || (f.tries >= 5 && f.rounds >= 3));   // (Ruby Heart is there from the start, 2026-12-30; 0 also reads as "nothing there yet": wait for the cursor, 2026-12-29 again)
        if (f.timer >= 6 && f.timer < 14 && ready) {
            if (!there) Logf("select feed: side %d pick %d: char 0x%02X taken with the cursor elsewhere", side + 1, pick + 1, want);
            f.st = F::OpenMenu; f.timer = 0; return 0;
        }
        if (f.timer < 14) return 0;
        if (ready) { f.st = F::OpenMenu; f.timer = 0; }
        else if (++f.tries > 6) { Logf("select feed: side %d pick %d could not reach char 0x%02X", side + 1, pick + 1, want); f.st = F::Position; f.tries = 0; f.rounds++; }
        else f.st = F::Position;
        return 0;
    }
    case F::OpenMenu:
        if (f.timer <= 3) return game::kLK;
        f.st = F::PlayerMenu; f.timer = 0;
        Logf("select: side %d slot %d assist menu open for player %d", side + 1, pick + 1, input::RealPlayer(v.picker) + 1);
        return 0;
    case F::PlayerMenu: {
        // The game's assist menu belongs to the turn player: up/down move, any attack confirms (the game
        // ignores confirms while the menu animates in). Nothing else reaches the real cursor.
        // The team's LAST confirm is held back: the colour phase runs first, so the match can't start
        // before colours are locked (Commit then releases it via F::Confirm).
        if ((g_team[side].loaded || v.fromPreset || (v.bot && !AutoAssist(side, pick))) && !Filler(side, pick)) {
            // (also a CPU fighter's random assist type)
            // Loaded preset: the mod steers the menu to the preset's assist type and confirms it (the
            // team's last confirm is held for the colour step as usual). Down / up step one row at a time
            // (works whether the menu wraps or not), each step checked against the record's live value.
            // (TheSplitScreenGuy 2026-12-09: a loaded line-up should go faster. Steps / confirms start as soon as the menu may take
            // them (kAutoFirst) and repeat every kAutoEvery frames; each step is checked against the record's live
            // value, so ones the game swallows while the menu animates in are simply pressed again. Was: wait 45
            // frames, steps every 16, confirms every 40 - about 1.8 s a pick.)
            if (f.timer <= kAutoFirst) return 0;
            // The menu never opened (the select wasn't taking buttons yet): the steps move the cursor over the characters
            // instead, forever (2026-12-30: a CPU's Ruby Heart, where the game's cursor starts, hung a tournament).
            if (*Ptr<uint8_t>(rec + game::kRecCharId) != FeedId(v) || f.timer > 600) {
                Logf("select feed: side %d pick %d: no assist menu, entered again", side + 1, pick + 1);
                f.st = F::Position; f.timer = f.tries = 0; f.holdWanted = false;
                return 0;
            }
            int cur = *Ptr<uint8_t>(rec + game::kRecAssistType) % 3;
            int want = v.lockAssist % 3;
            if (cur != want) { f.holdWanted = false; return (f.timer - kAutoFirst - 1) % kAutoEvery < 4 ? (want > cur ? game::kDown : game::kUp) : 0; }
            if (pick == 2) {
                f.st = F::Held; f.timer = 0;
                Logf("select: side %d slot 3 assist %c (preset), colour step skipped", side + 1, "abg"[want]);
                return 0;
            }
            // Wait a moment after the last step before confirming (the record follows the menu at once).
            if (!f.holdWanted) { f.holdWanted = true; f.tries = f.timer; }
            int t0 = f.timer - f.tries;
            return t0 >= 6 && (t0 - 6) % kAutoEvery < 4 ? game::kLK : 0;
        }
        if (AutoAssist(side, pick)) {
            // No assist choice: fillers never fight, a one-fighter team never calls an assist, and with
            // Player Assists the type is chosen per call (LK / HK / HP) in the match. The
            // default type is confirmed once the menu has animated in (retried if the game swallows it);
            // the team's last confirm is held for the colour phase as usual.
            if (pick == 2) {
                if (f.timer <= kAutoFirst) return 0;
                v.lockAssist = *Ptr<uint8_t>(rec + game::kRecAssistType) % 3;
                f.st = F::Held; f.timer = 0;
                Logf("select: side %d slot 3 assist auto-confirmed, colour selection starts", side + 1);
                return 0;
            }
            // The game takes the confirm once its menu has animated in; until then presses are ignored, so
            // they are repeated every kAutoEvery frames from kAutoFirst (was: first at 46, then every 40).
            if (f.timer <= kAutoFirst) return 0;
            return (f.timer - kAutoFirst - 1) % kAutoEvery < 4 ? game::kLK : 0;
        }
        if (v.picker < 0 || !input::Connected(v.picker)) return 0;
        uint32_t w = input::Word(v.picker);
        uint32_t out = w & (game::kUp | game::kDown);
        if (pick == 2) {
            // The last confirm never reaches the game (it would enter the team and skip the colours): a
            // press is remembered and becomes the hold once the menu has animated in (~45 frames). An
            // early press used to slip through when the game took it during the animation.
            if (w & kAttack) f.holdWanted = true;
            if (f.holdWanted && f.timer > 45) {
                v.lockAssist = *Ptr<uint8_t>(rec + game::kRecAssistType) % 3;
                f.st = F::Held; f.timer = 0; f.holdWanted = false;
                Logf("select: side %d slot 3 assist %c chosen, colour selection starts", side + 1, "abg"[v.lockAssist]);
            }
            return out;
        }
        if (w & kAttack) out |= game::kLK;
        return out;
    }
    case F::Held:
        return 0;   // menu stays open, waiting for the colour phase
    case F::WaitMenu:
        if (f.timer >= 70) { f.st = F::Adjust; f.timer = 0; }
        return 0;
    case F::Adjust: {
        int cur = *Ptr<uint8_t>(rec + game::kRecAssistType);
        if (cur == v.lockAssist) { f.st = F::Confirm; f.timer = 0; return 0; }
        f.dir = ((v.lockAssist - cur + 3) % 3 == 1) ? game::kDown : game::kUp;
        f.st = F::AdjustWait; f.timer = 0;
        return f.dir;
    }
    case F::AdjustWait:
        if (f.timer <= 3) return f.dir;   // hold the press a few frames
        if (f.timer >= 14) { f.st = F::Adjust; f.timer = 0; }
        return 0;
    case F::Confirm:
        if (f.timer <= 3) return game::kLK;
        f.st = F::WaitCommit; f.timer = 0;
        return 0;
    case F::WaitCommit:
        if (f.timer >= 90) { f.st = F::Confirm; f.timer = 0; }  // confirm swallowed (menu animation): retry
        return 0;
    default:
        return 0;
    }
}

}  // namespace

bool FeederBusy(int side) {
    // Busy = moving the hidden real cursor (not while the turn player uses the game's menu).
    return side >= 0 && side < 2 && g_lastFeed[side] && g_stepNo - g_lastFeed[side] < 3 &&
           g_f[side].st != F::PlayerMenu;
}

// Preset select skipped (rematch with the same characters, SetPresetSkip): MvC2's select stage (mode bytes
// [0x142EDF580]: [1] = 1 game, [2] = 1 select, [3] = sub-stage; FUN_140628D60 -> table 0x140A6FB00) runs
// the players' cursors in sub-stage 3 (FUN_14062C480): every frame FUN_14062B130 loads a slot's character
// when its +0x6C0 changes, and once the done mask S+0x33A04 equals the sides in play (mode +0x84 | +0x85)
// it moves on (4 / 5, then 6 = FUN_14062BB30: finalize, [2] = 2 the versus game, whose init copies +0x6C0
// character / +0x655 assist / +0x6C1 colour set / +0x6F0 per slot into the fighters). So at the first
// frame of sub-stage 3 every slot gets its character, assist type and colour, both pick counters 3 and the
// done mask set - the game loads and goes on to the VS screen without showing the select.
bool g_skipSelect = false;
bool g_skipFixPicks = false;   // the picks still have to be written at the versus game's start
int g_presetSpeed = -1;        // game speed of the replayed match (select result +0x656 -> mode +0x89; -1 = leave)
// The select's wrap-up (sub-stages 4 / 5) fills the slots from the cursors again (seen: Ruby Heart and
// neighbouring cells instead of the preset picks), so the picks are written once more right before the
// versus game's sub-stage 0 (mode [2] = 2, [3] = 0) copies +0x6C0 / +0x655 / +0x6C1 of each slot into the
// fighters and the match loader (FUN_14060D100 per fighter, sub-stage 5) loads them.
int ReplaySpeed() { return g_s->splitPreset ? g_s->replaySpeed : g_presetSpeed; }
void WritePicks(uintptr_t st, bool speed) {
    for (int s = 0; s < 2; s++)
        for (int k = 0; k < 3; k++) {
            if (s == 1 && selgame::ArcadeLaunch()) break;   // Arcade: side 2 is the arcade's CPU team (never ours)
            const VCursor& v = g_v[Owner(s, k)];
            uintptr_t rec = st + game::kCharRecBase + (s + k * 2) * game::kSideBlockStride;
            *Ptr<uint8_t>(rec + 0x6C0) = static_cast<uint8_t>(v.lockId);
            *Ptr<uint8_t>(rec + game::kRecAssistType) = static_cast<uint8_t>(v.lockAssist % 3);
            *Ptr<uint8_t>(rec + game::kRecColorSet) = static_cast<uint8_t>(skins::BaseSet(v.lockId, v.colorSet));
            // Game speed (Normal / Turbo 1 / Turbo 2), chosen with the select: the versus game's start copies
            // a side record's +0x656 into mode +0x89, which sets the fight's extra steps (team +0x50 / 0x51).
            // A skipped select left it 0 (TheSplitScreenGuy: the rematch felt slower).
            if (speed && ReplaySpeed() >= 0) *Ptr<uint8_t>(rec + 0x656) = static_cast<uint8_t>(ReplaySpeed());
        }
}
// speed = false: a normal select with duplicate characters (the game set the speed itself).
bool TryFixPicks(bool speed = true) {
    __try {
        uintptr_t st = State_();
        uint8_t* mb = *Ptr<uint8_t*>(game::kModePtr);
        if (!st || !mb || mb[1] != 1 || mb[2] != 2 || mb[3] != 0) return false;
        WritePicks(st, speed);
        // Also the speed itself: sub-stage 0 only copies +0x656 to mode +0x89 when mode +0x49 > 3; normally
        // the select's wrap-up (skipped here) has set it.
        if (speed && ReplaySpeed() >= 0) mb[0x89] = static_cast<uint8_t>(ReplaySpeed());
        if (speed) Logf("select: skipped select's picks written for the match load (speed %d, instance %d)", ReplaySpeed(), Instance());
        else Logf("select: picks with duplicate characters written for the match load");
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// Arcade with the same character more than once (TheSplitScreenGuy 2026-12-19): the arcade plays up to 9 matches off one select.
// TryFixPicks puts the real characters in at the first match load; at the start of every later match load
// (02-01-02-00, entered) the player team's picks are written again, in case the arcade refills its records from the
// select's entries (the placeholders). Logged when a record had changed, so a test log shows whether it was needed.
void ArcadeRepicks() {
    static bool wasLoad = false;
    __try {
        uintptr_t st = State_();
        uint8_t* mb = *Ptr<uint8_t*>(game::kModePtr);
        const bool load = st && mb && mb[0] == 2 && mb[1] == 1 && mb[2] == 2 && mb[3] == 0;
        const bool edge = load && !wasLoad;
        wasLoad = load;
        if (!edge || !g_arcDup || g_s->dupFix || !selgame::ArcadeLaunch() || !g_partyActive) return;
        int changed = 0;
        for (int k = 0; k < 3; k++) {
            const int id = g_v[Owner(0, k)].lockId;
            if (id >= 0 && *Ptr<uint8_t>(st + game::kCharRecBase + size_t(k) * 2 * game::kSideBlockStride + 0x6C0) != uint8_t(id)) changed++;
        }
        WritePicks(st, false);   // (side 1 untouched in Arcade)
        Logf("select: arcade match load: team picks written again (%d record(s) had changed)", changed);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Arcade select time-out (user's Deck test 2026-12-19: "I picked Iceman, but in the game Ruby Heart was chosen").
// The arcade's character select has a countdown (Versus has none). When it runs out the game commits all three picks
// from ITS cursor, which the mod never moves (P1's start cell = Ruby Heart), and leaves the select (mode 02-01-01-05)
// while the mod's team is still choosing (log: no lock line, picks 0/3 -> 3/3 about 64 s after 01-03-00). Now, as the
// arcade itself does on a time-out, each slot gets what its cursor is on (the "?" box / an Abyss cell: a random
// character); fillers and placeholders as for a normal select, and the picks are written over the game's at every
// match load (TryFixPicks at the first, ArcadeRepicks after; in Arcade only the player team's records are written).
// (Better still would be stopping the countdown itself; its address isn't known yet.)
void ArcadeTimeOut() {
    if (!selgame::ArcadeLaunch() || Instance() != 0) return;
    Team& t = g_team[0];
    if (t.phase != Phase::Chars && t.phase != Phase::Assist && t.phase != Phase::Colors) return;
    __try {
        const uint8_t* mb = *Ptr<uint8_t*>(game::kModePtr);
        if (!mb || mb[0] != 2 || mb[1] != 1 || mb[2] != 1 || mb[3] < 5) return;   // still choosing
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    const Phase was = t.phase;
    if (was == Phase::Chars) {
        for (int s = 0; s < 3; s++) {
            VCursor& v = g_v[Owner(0, s)];
            if (Filler(0, s) || v.state != State::Browse) continue;
            int id = CellId(v.x, v.y);
            if (RandomCell(v.x, v.y) || id < 0 || id > 0x3A || IsBoss(id)) id = RandomChar();
            v.lockId = id;
            v.state = State::Locked;
            v.menu = v.lockAssist = DefaultAssist(id);
            Logf("select: arcade: time ran out: side 1 slot %d gets char 0x%02X (its cursor's)", s + 1, id);
        }
        AssignFillers(0);
        ComputeFeedIds(0);
    }
    for (int s = 0; s < 3; s++) {
        VCursor& v = g_v[Owner(0, s)];
        if (v.lockId < 0 || v.lockId > 0x3A) { v.lockId = RandomChar(); v.lockAssist = DefaultAssist(v.lockId); }
        v.state = State::Locked;
        v.colorLocked = true;
        v.rndSkin = false;
        v.fed = true; v.assistDone = true;
    }
    ArcadeSpreadColors(0);
    for (int s = 0; s < 3; s++) skins::Assign(Owner(0, s), g_v[Owner(0, s)].lockId, g_v[Owner(0, s)].colorSet);
    g_s->dupFix = true;   // the game's picks are its cursor's: ours go in at the match load
    g_arcDup = true;      // ... and again at every later match load
    t.phase = Phase::Done;
    t.panelOpen = false;
    Logf("select: arcade: time ran out during the %s: picks 0x%02X 0x%02X 0x%02X written at the match load",
         was == Phase::Chars ? "character choice" : was == Phase::Assist ? "assist turns" : "colour choice",
         g_v[Owner(0, 0)].lockId, g_v[Owner(0, 1)].lockId, g_v[Owner(0, 2)].lockId);
}
bool TrySkipSelect() {
    __try {
        uintptr_t st = State_();
        uint8_t* mb = *Ptr<uint8_t*>(game::kModePtr);
        if (!st || !mb || mb[1] != 1 || mb[2] != 1 || mb[3] != 3) return false;
        for (int s = 0; s < 2; s++) {
            bool used[0x40] = {};
            for (int k = 0; k < g_size[s]; k++) { int id = g_v[Owner(s, k)].lockId; if (id >= 0 && id < 0x40) used[id] = true; }
            for (int k = 0; k < 3; k++) {
                VCursor& v = g_v[Owner(s, k)];
                if (k >= g_size[s] || v.lockId < 0) {   // filler: any character not on the team (KO'd from the start)
                    int id = 0;
                    while (id < 0x3B && (used[id] || (id >= 0x18 && id <= 0x1A))) id++;
                    used[id] = true;
                    v.lockId = id; v.colorSet = 0; v.lockAssist = 0;
                }
                uintptr_t rec = Record(s, k);
                *Ptr<uint8_t>(rec + 0x6C0) = static_cast<uint8_t>(v.lockId);
                *Ptr<uint8_t>(rec + game::kRecAssistType) = static_cast<uint8_t>(v.lockAssist % 3);
                *Ptr<uint8_t>(rec + game::kRecColorSet) = static_cast<uint8_t>(skins::BaseSet(v.lockId, v.colorSet));
                skins::Assign(Owner(s, k), v.lockId, v.colorSet);
                v.state = State::Locked; v.colorLocked = true; v.fed = true; v.assistDone = true;
            }
            *Ptr<uint8_t>(st + game::kPickCount + s * game::kSideBlockStride) = 3;
            // The side's select code rewrites the current slot's (slot 1) +0x6C0 from the game's cursor every
            // frame before the done check: the cursor goes onto slot 1's character (seen: 1P's start cell, Ruby
            // Heart, replaced a preset Cable).
            int cx, cy;
            if (!IsBoss(g_v[Owner(s, 0)].lockId) && CellOf(g_v[Owner(s, 0)].lockId, &cx, &cy)) {
                *Ptr<uint8_t>(st + game::kCursorX + s) = static_cast<uint8_t>(cx);
                *Ptr<uint8_t>(st + game::kCursorY + s) = static_cast<uint8_t>(cy);
            }
            g_team[s].phase = Phase::Done;
        }
        *Ptr<uint32_t>(st + 0x33A04) = static_cast<uint32_t>(mb[0x84] | mb[0x85]);
        (g_s->splitPreset ? g_s->fixPicks : g_skipFixPicks) = true;
        // Same characters, same stage: the last party match's stage instead of the game's random one.
        if (g_lastStage >= 0 && g_partyActive && selgame::VersusMode() >= 0) {
            g_s->forceStage = g_lastStage;
            g_s->forceSince = GetTickCount();
        }
        Logf("select: preset select skipped (picks written, done mask %X, stage %02X, instance %d)", mb[0x84] | mb[0x85],
             g_s->forceStage & 0xFF, Instance());
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ---- Live hero-card portraits (TheSplitScreenGuy 2026-12-04) -----------------------------------------------------
// The side banners 0x810 / 0x811 (the "YOUR n HERO" cards beside the sphere + the name strip under the
// preview) only get a pick's portrait when the game loads it: FUN_14062B130 calls FUN_140616730(record)
// whenever record +0x6C0 differs from the int at 0x142EEEA40 + record * 4 (what it copied last), then sets
// 0x142EDF543 = 1 and 0x142EDF546 |= side + 1 (staging upload). The mod's cursors never move the real one,
// so the cards stayed on the placeholders until the feeder entered the picks. Here every slot's card shows
// the character its player hovers (once locked: the locked one): FUN_140616730 is called with +0x6C0 set to
// it for the call only (it copies the portrait strip into the slot's column and that character's name
// into the name strip, from art already in memory). Stops when the feeder enters picks (Commit): from then
// on the game's own copies are right. Re-done when the game copied over a column (its value changed).
constexpr uintptr_t kFnCardCopy = 0x140616730, kCardDirty = 0x142EDF543, kCardSides = 0x142EDF546;
constexpr uintptr_t kCardLoaded = 0x142EEEA40;
void BossStrip(int side, int pick) {
    const int ch = g_s->bannerBoss[side];
    if (!artrep::BossStrip(side, pick, ch)) return;
    __try {
        *Ptr<uint8_t>(kCardDirty) = 1;
        *Ptr<uint8_t>(kCardSides) |= static_cast<uint8_t>(side + 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void RestoreSlotChar(uint8_t* p, int v) {
    __try { *p = static_cast<uint8_t>(v); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void LiveCards() {
    uintptr_t st = State_();
    if (!st) return;
    // Only while the players choose (mode [1] = 1 game, [2] = 1 select, [3] = 3). FUN_140616730 reads the portrait
    // art through S+0x94 (the select screen's art); once the select wraps up and the match loads, that art is gone
    // while a team can still be in Chars / Assist / Colors here - the copy then read unmapped memory ("CRASH? AV rip
    // 0x140616801" at match loads, caught by the __except below; fixed 2026-12-09).
    __try {
        const uint8_t* mb = *Ptr<uint8_t*>(game::kModePtr);
        if (!mb || mb[1] != 1 || mb[2] != 1 || mb[3] != 3) return;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    for (int side = 0; side < 2; side++) {
        Phase ph = g_team[side].phase;
        if (ph != Phase::Chars && ph != Phase::Assist && ph != Phase::Colors) continue;
        for (int s = 0; s < 3; s++) {
            if (Filler(side, s)) continue;
            const int owner = Owner(side, s), r = owner;   // record index = side + 2 * pick = owner
            const VCursor& v = g_v[owner];
            // (a fed Abyss slot stays watched: its stand-in's name is replaced below)
            if (!v.active || (v.fed && !IsBoss(v.lockId))) continue;
            int ch;
            if (v.state == State::Browse) {
                // a teammate runs this slot but is still on another one: nothing to show yet
                if (ph == Phase::Chars && v.picker >= 0 && v.picker != owner && ActiveSlotOf(side, v.picker) != s) continue;
                ch = RandomCell(v.x, v.y) ? v.cycleId : CellId(v.x, v.y);
            } else {
                ch = v.lockId;
            }
            if (ch < 0 || ch > 0x3A) continue;   // empty cell: the card keeps what it showed
            if (IsBoss(ch)) {   // Abyss: no select art; its strip is written below, the name is drawn by selui
                // Also when the game copied this slot's card itself: the feeder enters a stand-in (ComputeFeedIds: the
                // lowest free character, usually Ryu), and with a preset the banner no longer belonged to the Abyss by
                // then (a later slot had taken it), so "RYU" stayed (TheSplitScreenGuy 2026-12-18).
                int game = g_s->cardGame[r];
                __try { game = *Ptr<int>(kCardLoaded + size_t(r) * 4); } __except (EXCEPTION_EXECUTE_HANDLER) {}
                if (g_s->cardShown[r] != ch || game != g_s->cardGame[r]) {
                    g_s->cardShown[r] = ch;
                    g_s->cardGame[r] = game;
                    g_s->bannerBoss[side] = ch;
                    BossStrip(side, s);
                }
                continue;
            }
            uint8_t* slotChar = Ptr<uint8_t>(st + game::kCharRecBase + size_t(r) * game::kSideBlockStride + 0x6C0);
            int old = -1;   // the slot's real character: always put back, also when the copy faults (before, a fault
                            // left the hovered character in +0x6C0)
            __try {
                int game = *Ptr<int>(kCardLoaded + size_t(r) * 4);
                if (ch == g_s->cardShown[r] && game == g_s->cardGame[r]) continue;
                old = *slotChar;
                *slotChar = static_cast<uint8_t>(ch);
                reinterpret_cast<void (*)(unsigned)>(kFnCardCopy)(static_cast<unsigned>(r));
                *slotChar = static_cast<uint8_t>(old);
                old = -1;
                *Ptr<uint8_t>(kCardDirty) = 1;
                *Ptr<uint8_t>(kCardSides) |= static_cast<uint8_t>(side + 1);
                g_s->cardShown[r] = ch;
                g_s->cardGame[r] = game;
                g_s->bannerBoss[side] = -1;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                g_s->cardShown[r] = ch;
            }
            if (old >= 0) RestoreSlotChar(slotChar, old);
        }
        // Abyss on the banner: its name strip is the game's "ABYSS" + the form number, kept there every frame (the
        // game's own copies would put back the placeholder's name).
        if (g_s->bannerBoss[side] >= 0 && artrep::BossName(side, g_s->bannerBoss[side])) {
            __try {
                *Ptr<uint8_t>(kCardDirty) = 1;
                *Ptr<uint8_t>(kCardSides) |= static_cast<uint8_t>(side + 1);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
}

// Simultaneous: this cell's picks, kept for a rematch when its select ends, and its game speed once its match loads. Not
// a final match's (a preset select that isn't a replay).
void KeepSplitPicks(bool inSelect) {
    if (inSelect || !SplitSelect() || (g_s->preset && !g_s->splitPreset)) return;
    SplitPicks& k = g_splitLast[Instance()];
    if (g_wasInSelect && g_team[0].phase == Phase::Done && g_team[1].phase == Phase::Done) {
        SplitPicks n;
        n.ok = true;
        n.size = g_size[0];
        for (int s = 0; s < 2; s++)
            for (int i = 0; i < g_size[s] && i < 3; i++) {
                const VCursor& v = g_v[Owner(s, i)];
                if (v.lockId < 0) n.ok = false;
                n.pick[s][i] = PresetPick{v.lockId, v.colorSet};
                n.assist[s][i] = v.lockAssist % 3;
            }
        k = n;
    }
    if (!k.ok || k.speed >= 0) return;
    __try {
        const uint8_t* mb = *Ptr<uint8_t*>(game::kModePtr);
        if (mb && mb[1] == 1 && mb[2] == 2 && mb[3] >= 3) k.speed = mb[0x89];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

int g_sharedSpeed = -1;   // the speed this select's matches share (SpeedMenuWord)
void Update(bool inSelect, void (*log)(const char*)) {
    g_log = log;
    g_stepNo++;
    KeepSplitPicks(inSelect);
    if (inSelect && !g_wasInSelect) {
        Reset(); g_f[0] = g_f[1] = Feeder{}; skins::ClearAssignments();
        g_lineupBoth = false;
        g_s->stage = {};
        g_s->music = {};
        g_s->boss = {};
        g_s->forceStage = -1;
        for (int r = 0; r < 6; r++) g_s->cardShown[r] = g_s->cardGame[r] = -1;
        g_s->bannerBoss[0] = g_s->bannerBoss[1] = -1;
        if (Instance() == 0) g_splitStage = -1;
        g_hostCell = FindHostCell();
        int mode = selgame::VersusMode();
        for (int s = 0; s < 2; s++) g_size[s] = g_sizeOverride ? g_sizeOverride : selgame::TeamPicks(mode, s);
        // Player Assists skips assist select (teammates choose with the button they call with). In a
        // Simultaneous cell one player runs the whole team, assists as usual (a lone fighter = auto anyway).
        // Hero Clash never has assist select (TheSplitScreenGuy 2026-12-04: 4 real players were asked for assist types). The
        // Assist Calls row is greyed for it, but keeps the value chosen for an earlier team game: "On-screen
        // Player" (0) made the menus appear (test runs always started on the default, 1).
        g_autoAssist = mode >= 0 && (selgame::MatchType() == 1 || selgame::HeroClash());
        // Arcade (TheSplitScreenGuy 2026-12-19): Each Player = teammates choose their assist type with the button they call with;
        // Team Brawl has no assists (everyone is on screen).
        if (selgame::ArcadeLaunch() && (selgame::MatchType() == 1 || selgame::ArcadeBrawl())) g_autoAssist = true;
        g_s->preset = g_s->splitPreset = g_s->skipWait = g_s->fixPicks = false;
        g_s->skipFrames = 0;
        g_s->dupFix = false;
        g_arcDup = false;
        g_s->allMsg = g_s->allTimer = 0;
        g_s->nobody = true;
        g_s->speedDone = false;
        if (Instance() == 0) g_sharedSpeed = -1;
        for (int p = 0; p < 6; p++) if (input::Connected(p)) g_s->nobody = false;
        if (g_s->nobody) Logf("select: nobody has a controller here (instance %d): CPU picks, stage and music", Instance());
        if (g_presetPending && Instance() == 0) {
            g_presetPending = false;
            g_s->preset = true;
            g_autoAssist = true;
            for (int s = 0; s < 2; s++) {
                g_size[s] = g_presetSize[s];
                for (int k = 0; k < g_size[s]; k++) {
                    VCursor& v = g_v[Owner(s, k)];
                    const PresetPick& p = g_presetPick[s][k];
                    int x, y;
                    if (!CellOf(p.charId, &x, &y)) continue;
                    v.x = x; v.y = y;
                    v.state = State::Locked;
                    v.lockId = p.charId;
                    v.menu = v.lockAssist = DefaultAssist(p.charId);
                    v.colorSet = p.colorSet;
                    Logf("select: preset side %d slot %d: char 0x%02X colour %d", s + 1, k + 1, p.charId, p.colorSet);
                }
            }
        }
        if (SplitPicks& n = g_splitNext[Instance()]; n.ok && SplitSelect() && !g_s->preset) {   // Simultaneous rematch
            n.ok = false;
            g_s->preset = g_s->splitPreset = g_s->skipWait = true;
            g_s->replaySpeed = n.speed;
            g_autoAssist = true;
            for (int s = 0; s < 2; s++) {
                g_size[s] = n.size;
                for (int k = 0; k < n.size; k++) {
                    VCursor& v = g_v[Owner(s, k)];
                    int x, y;
                    if (CellOf(n.pick[s][k].charId, &x, &y)) { v.x = x; v.y = y; }
                    v.state = State::Locked;
                    v.lockId = n.pick[s][k].charId;
                    v.menu = v.lockAssist = n.assist[s][k];
                    v.colorSet = n.pick[s][k].colorSet;
                    Logf("select: replay instance %d side %d slot %d: char 0x%02X colour %d assist %c", Instance(), s + 1, k + 1,
                         v.lockId, v.colorSet, "abg"[v.lockAssist]);
                }
            }
        }
        Logf("select: party select started (instance %d, %d vs %d%s%s)", Instance(), g_size[0], g_size[1],
             g_autoAssist ? ", no assist select (Player Assists)" : "", g_s->preset ? ", preset picks" : "");
        // the stage selector's list, read again now in the background (the editor may have changed stages), so it is
        // complete when the selector opens (TheSplitScreenGuy 2026-12-19)
        if (Instance() == 0) customstage::RefreshList();
    }
    g_wasInSelect = inSelect;
    if (g_skipFixPicks && Instance() == 0 && TryFixPicks()) g_skipFixPicks = false;
    if (g_s->fixPicks && TryFixPicks()) g_s->fixPicks = false;
    ArcadeRepicks();   // (before the first fix below clears dupFix: that load is TryFixPicks' own)
    if (g_s->dupFix && TryFixPicks(false)) g_s->dupFix = false;   // duplicates: the real characters (this cell)
    ForceStage();
    if (!inSelect) return;
    if (g_s->preset && g_skipSelect && Instance() == 0) {
        if (TrySkipSelect()) g_skipSelect = false;
        else return;   // until sub-stage 3: no feeding meanwhile
    }
    if (g_s->skipWait) {
        // Every cell waits until match 1's select has been copied for a final match (simul MaybeSaveBase, ~20 frames)
        if ((simul::SelectCopyPending() && ++g_s->skipFrames < 300) || !TrySkipSelect()) return;
        g_s->skipWait = false;
    }
    for (int p = 0; p < 6; p++) {   // raw pad edges (presets panel buttons)
        uint32_t raw = input::Connected(p) ? input::Pad(p) : 0;
        g_in[p].rawDown = raw & ~g_in[p].prevRaw;
        g_in[p].prevRaw = raw;
    }
    ArcadeTimeOut();
    for (int side = 0; side < 2; side++) UpdateTeam(side);
    LiveCards();
    // Hero Clash: RB saves the whole line-up once both teams are locked (any connected player).
    if (g_s->allMsg == 3 && g_s->allTimer > 0 && --g_s->allTimer == 0) g_s->allMsg = 0;
    if (CanSaveAll())
        for (int p = 0; p < 6; p++)
            if (input::Connected(p) && (g_in[p].rawDown & input::kPadRB)) {
                Logf("presets: player %d saves the whole line-up (%d fighters)", input::RealPlayer(p) + 1, Total());
                SaveAll();
                break;
            }
    BossUpdate();
    StageUpdate();
    MusicUpdate();
    // Mark picks as fed once the side's pick counter has moved past their slot.
    uintptr_t st = State_();
    if (!st) return;
    for (int side = 0; side < 2; side++) {
        Team& t = g_team[side];
        // Chosen colour sets go into the fighter records (+0x6C1, read by the match loader FUN_14060D100);
        // written every frame so the game's own value from the confirm button doesn't stick.
        if (t.phase == Phase::Colors || t.phase == Phase::Commit || t.phase == Phase::Done)
            for (int s = 0; s < 3; s++) {
                uintptr_t rec = Record(side, s);
                const VCursor& v = g_v[Owner(side, s)];
                TestColor(side, s, &g_v[Owner(side, s)].colorSet);
                if (rec) *Ptr<uint8_t>(rec + game::kRecColorSet) = static_cast<uint8_t>(skins::BaseSet(v.lockId, v.colorSet));
                skins::Assign(Owner(side, s), v.lockId, v.colorSet);
            }
        if (t.phase != Phase::Assist && t.phase != Phase::Colors && t.phase != Phase::Commit) continue;
        int count = *Ptr<uint8_t>(st + game::kPickCount + side * game::kSideBlockStride);
        for (int s = 0; s < 3; s++) {
            VCursor& v = g_v[Owner(side, s)];
            if (!v.fed && count > s && count <= 3) {
                v.fed = true;
                v.assistDone = true;
                v.lockAssist = *Ptr<uint8_t>(Record(side, s) + game::kRecAssistType) % 3;
                if (v.feedId >= 0 && v.feedId != v.lockId) {   // entered as a placeholder: the real character
                    *Ptr<uint8_t>(Record(side, s) + 0x6C0) = static_cast<uint8_t>(v.lockId);
                    Logf("select: side %d slot %d placeholder 0x%02X -> real char 0x%02X", side + 1, s + 1, v.feedId, v.lockId);
                }
                Logf("select: slot %d (player %d: char 0x%02X type %c) committed for side %d", s + 1,
                     input::RealPlayer(v.picker >= 0 ? v.picker : Owner(side, s)) + 1, v.lockId, "abg"[v.lockAssist], side + 1);
            }
        }
        if (count >= 3 && t.phase == Phase::Commit) t.phase = Phase::Done;
    }
}

bool SideWord(int side, int pickCount, uint32_t* word) {
    if (!g_wasInSelect || side < 0 || side > 1) return false;
    if (g_s->skipWait) { *word = 0; return true; }   // a replay about to skip its select: no button reaches the game's cursor
    Team& t = g_team[side];
    if (t.phase == Phase::None || t.phase == Phase::Done) return false;
    if (pickCount < 0 || pickCount > 2) return false;
    // Real cursor idles while players choose; the game's assist menu just waits during the colour phase.
    if (t.phase != Phase::Assist && t.phase != Phase::Commit) { *word = 0; return true; }
    VCursor& v = g_v[Owner(side, pickCount)];
    *word = Feed(side, pickCount, v, Owner(side, pickCount));
    return true;
}

View Get(int owner) {
    View r{};
    if (owner < 0 || owner > 5 || !g_wasInSelect) return r;
    const VCursor& v = g_v[owner];
    r.active = v.active && g_team[owner % 2].phase != Phase::None;
    r.picker = v.picker;
    r.x = v.x; r.y = v.y; r.charId = CellId(v.x, v.y);
    if (RandomCell(v.x, v.y) && v.state == State::Browse) r.charId = v.cycleId;   // "?" box: the cycling preview
    // (2026-12-04: this line had been joined onto the comment above since the "?" box went in, so the view never
    // got the locked character / state / assist - the skin list showed character 0's (Ryu's) skins for everyone)
    r.state = v.state; r.menu = v.menu; r.lockId = v.lockId; r.lockAssist = v.lockAssist;
    r.assistDone = v.assistDone; r.fed = v.fed;
    r.colorSet = v.colorSet; r.colorLocked = v.colorLocked;
    r.bot = v.bot; r.rndSkin = v.rndSkin;
    r.colorTurn = g_team[owner % 2].phase == Phase::Colors && v.picker >= 0 &&
                  ColorSlotOf(owner % 2, v.picker) == owner / 2 && !v.colorLocked;
    r.waiting = r.active && g_team[owner % 2].phase == Phase::Chars && v.state == State::Browse &&
                v.picker >= 0 && v.picker != owner && ActiveSlotOf(owner % 2, v.picker) != owner / 2;
    return r;
}

PanelView Panel(int side) {
    PanelView r{};
    r.lead = -1;
    if ((side != 0 && side != 1) || !g_wasInSelect) return r;
    const Team& t = g_team[side];
    r.lead = Lead(side);
    r.nTabs = Tabs(side, r.tabs);
    r.size = TabSize(side);
    r.list = PanelList(side);
    r.tab = g_team[side].panelTab;
    r.total = Total();
    r.canSaveAll = side == 0 && CanSaveAll();
    r.saveAllMsg = side == 0 && AllLocked() ? g_s->allMsg : 0;
    r.canOpen = PanelAllowed(side) && !t.panelOpen;
    r.open = t.panelOpen;
    r.slide = t.slide;
    r.sel = t.panelSel;
    r.loaded = t.loaded;
    r.canSave = !g_s->preset && !selgame::BossClash() && (t.phase == Phase::Commit || t.phase == Phase::Done) && (t.saveMsg == 0 || (t.saveMsg == 3 && !t.saveTimer));
    r.saveMsg = (t.phase == Phase::Commit || t.phase == Phase::Done) ? t.saveMsg : 0;
    r.saveX = SaveWithX(side);
    return r;
}

BossView Boss() {
    BossView r{};
    r.leads[0] = r.leads[1] = -1;
    r.preset = -1;
    if (!g_wasInSelect || !g_s->boss.open) return r;
    const auto& b = g_s->boss;
    r.open = true;
    r.list = b.list;
    r.sel = b.list ? b.lsel : b.sel;
    r.frames = b.frames;
    r.mover = b.mover;
    r.leads[0] = Lead(0);
    r.leads[1] = Lead(1);
    r.hero = PickOf(g_v[0]);
    const auto& list = presets::List(presets::kBossList);
    presets::Preset now = BossNowPreset();
    for (int i = 0; i < int(list.size()) && r.preset < 0; i++) if (presets::Same(list[size_t(i)], now)) r.preset = i;
    if (b.list && b.lsel >= 0 && b.lsel < int(list.size())) now = list[size_t(b.lsel)];
    r.boss = now.picks[0];
    for (int k = 0; k < selgame::kBossSetN; k++) r.set[k] = now.boss[k];
    r.msg = b.frames < b.msgTo ? b.msg : nullptr;
    return r;
}

bool PlatformsAlwaysHere() {
    if (!g_wasInSelect) return false;
    const auto& g = g_s->stage;
    const int tab = g.fpN > 1 ? g.fpTab : g.tab;
    const auto& l = TabStages(tab);
    const int k = g.fpN > 1 ? g.fpIdx : tab == kTabFav ? g.fmsel : tab == 0 ? g.msel : g.csel;
    return k >= 0 && k < int(l.size()) && l[size_t(k)].platAlways;
}
StageView Stage() {
    StageView r{};
    r.leads[0] = r.leads[1] = -1;
    if (!g_wasInSelect) return r;
    const auto& g = g_s->stage;
    r.open = g.open;
    r.waiting = g.waiting;
    const auto& m0 = g_states[HostCell()].music;
    r.waitMatch = HostCell() + 1;
    r.waitStep = m0.chosen ? 3 : !m0.open ? 0 : m0.dr ? 2 : 1;
    r.tab = g.tab;
    r.csel = g.csel;
    r.msel = g.tab == kTabFav ? g.fmsel : g.msel;   // (FAVORITES has its own cursor)
    r.sel = g.tab == kTabFav ? g.fsel : g.sel;
    r.frames = g.frames;
    r.mover = g.mover;
    r.leads[0] = Lead(0);
    r.leads[1] = Lead(1);
    r.floorN = g.fpN; r.floorSel = g.fpSel; r.floorTab = g.fpTab; r.floorIdx = g.fpIdx; r.floorFrames = g.fpFrames;
    return r;
}

MusicView Music() {
    MusicView r{};
    r.leads[0] = r.leads[1] = -1;
    r.stage = -1;
    if (!g_wasInSelect) return r;
    const auto& m = g_s->music;
    r.open = m.open;
    r.sel = m.sel;
    r.tab = m.tab;
    r.frames = m.frames;
    r.mover = m.mover;
    r.leads[0] = Lead(0);
    r.leads[1] = Lead(1);
    r.stage = g_s->forceStage;
    r.dr = m.dr;
    r.drPage = m.drPage;
    r.drSub = m.drSub;
    return r;
}
std::vector<DrRow> DrRows() { return BuildDrRows(g_s->music.drPage, g_s->music.drSub); }
int DrSel() { return g_s->music.drSel; }
std::string DrHeading() {
    const auto& m = g_s->music;
    if (m.drSub < 0) return m.drPage == 0 ? "DANGER ROOM - STAGES" : "DANGER ROOM - MUSIC";
    if (m.drSub == kDrSubPresets) return "DANGER ROOM - PRESETS";
    if (m.drSub == kDrSubFilters) return "DANGER ROOM - MORE FILTERS";
    if (m.drPage == 0) {
        const auto tabs = DrStageTabs();
        return m.drSub < int(tabs.size()) ? "DANGER ROOM - " + Upper(customstage::TabName(tabs[size_t(m.drSub)])) + " STAGES" : "DANGER ROOM";
    }
    const auto games = DrGames();
    return m.drSub < int(games.size()) ? std::string("DANGER ROOM - ") + music::TabName(games[size_t(m.drSub)]) + " SONGS" : "DANGER ROOM";
}
std::string DrCount() {
    char b[64];
    if (g_s->music.frames < g_drMsgTo) return g_drMsg;
    if (g_s->music.drSub == kDrSubPresets) return g_drPresets.empty() ? "NO PRESETS YET - MAKE THEM IN THE EDITOR" : "FOR THIS MATCH - MADE IN THE EDITOR";
    const int gone = DrMissing();
    if (g_s->music.drPage == 0 && gone) _snprintf_s(b, _TRUNCATE, "%d STAGES - %d OF THE PRESET NOT HERE", DrStageCount(), gone);
    else if (g_s->music.drPage == 0) _snprintf_s(b, _TRUNCATE, "%d STAGES IN THE ROTATION", DrStageCount());
    else _snprintf_s(b, _TRUNCATE, "%d SONGS IN THE MIX", DrSongCount());
    return b;
}

void SetPartyActive(bool on) { g_partyActive = on; }
void SetSizeOverride(int n) { g_sizeOverride = n >= 1 && n <= 3 ? n : 0; }
void SetPreset(const int size[2], const PresetPick picks[2][3]) {
    for (int s = 0; s < 2; s++) {
        g_presetSize[s] = size[s] < 1 ? 1 : size[s] > 3 ? 3 : size[s];
        for (int k = 0; k < 3; k++) g_presetPick[s][k] = picks[s][k];
    }
    g_presetPending = true;
    g_states[0].wasInSelect = false;   // the restored select counts as a new one
}
bool ReplaySplit(int cells, int size) {
    if (cells < 1 || cells > kInstances) return false;
    for (int k = 0; k < cells; k++) if (!g_splitLast[k].ok || g_splitLast[k].size != size) return false;
    for (int k = 0; k < kInstances; k++) { g_splitNext[k] = g_splitLast[k]; g_splitNext[k].ok = k < cells; }
    return true;
}
void KeepRound() {
    for (int k = 0; k < kInstances; k++) {
        const SplitPicks& p = g_splitRound[k] = g_splitLast[k];
        Logf("select: round 1 picks, match %d: %s %02X %02X %02X vs %02X %02X %02X", k + 1, p.ok ? "kept" : "MISSING", p.pick[0][0].charId & 0xFF,
             p.pick[0][1].charId & 0xFF, p.pick[0][2].charId & 0xFF, p.pick[1][0].charId & 0xFF, p.pick[1][1].charId & 0xFF, p.pick[1][2].charId & 0xFF);
    }
}
void ReplayNone() { for (auto& k : g_splitNext) k = SplitPicks{}; }
bool ReplayPairs(int cells, const int players[3][2]) {
    if (cells < 1 || cells > kInstances) return false;
    for (int k = 0; k < cells; k++)
        for (int s = 0; s < 2; s++) if (players[k][s] < 0 || players[k][s] > 5 || !g_splitRound[players[k][s] / 2].ok) return false;
    for (int k = 0; k < kInstances; k++) {
        SplitPicks n;
        n.ok = k < cells;
        for (int s = 0; s < 2 && n.ok; s++) {
            const SplitPicks& from = g_splitRound[players[k][s] / 2];
            const int fs = players[k][s] % 2;
            for (int i = 0; i < 3; i++) { n.pick[s][i] = from.pick[fs][i]; n.assist[s][i] = from.assist[fs][i]; }
            n.size = from.size;
            n.speed = g_splitRound[0].speed;
        }
        g_splitNext[k] = n;
    }
    return true;
}
void ForgetSplit(bool replay) {
    if (replay) for (auto& k : g_splitRound) k = SplitPicks{};
    for (auto& k : g_splitLast) k = SplitPicks{};
    if (replay) for (auto& k : g_splitNext) k = SplitPicks{};
}
bool AnyInSelect() {
    for (const auto& s : g_states) if (s.wasInSelect) return true;
    return false;
}
bool LastPick(int owner, int* charId, int* colorSet) {
    if (owner < 0 || owner > 5 || g_v[owner].lockId < 0) return false;
    *charId = g_v[owner].lockId;
    *colorSet = g_v[owner].colorSet;
    return true;
}
bool InSelect() { return g_wasInSelect; }
bool PresetRunning() { return g_wasInSelect && g_s->preset; }
void SetPresetSkip(bool on) { g_skipSelect = on; }
void SetPresetSpeed(int speed) { g_presetSpeed = speed; }
void SetInstance(int k) { g_s = &g_states[k < 0 || k >= kInstances ? 0 : k]; }
int Instance() { return int(g_s - g_states); }
void CopyInstance(int to, int from) {
    if (to >= 0 && to < kInstances && from >= 0 && from < kInstances && to != from) g_states[to] = g_states[from];
}
int TeamSize(int side) { return g_partyActive && (side == 0 || side == 1) ? g_size[side] : 3; }
bool BossCellsOn() { return g_partyActive && BossOk(0); }
bool BossPicked(int side) {
    if (!g_partyActive || (side != 0 && side != 1)) return false;
    for (int k = 0; k < 3 && k < g_size[side]; k++)
        if (IsBoss(g_v[Owner(side, k)].lockId)) return true;
    return false;
}
int BannerBoss(int side) { return g_wasInSelect && (side == 0 || side == 1) ? g_s->bannerBoss[side] : -1; }

bool AutoTurn(int side) {
    if (TeamPhase(side) != Phase::Assist) return false;
    int turn = g_team[side].turn;
    return turn >= 0 && (AutoAssist(side, turn) || g_team[side].loaded || g_v[Owner(side, turn)].bot ||
                         g_v[Owner(side, turn)].fromPreset);
}

bool AutoPicking() {
    // Only hidden filler picks are silent (TheSplitScreenGuy 2026-11-20): a player's own pick is heard, even when the
    // mod confirms its assist type itself. Filler turns = the assist turn (taken from the pick counter in
    // Update, before the game's step, so the sound of the pick entered in this step still counts for the
    // turn it belongs to) on a filler slot, or the release of the held last pick (slot 3) when it's a filler.
    // ... and assist turns the mod confirms itself (hidden menu): the player already heard their pick when
    // they locked it (PlaySelectSound), so the game's delayed copy would be a second one.
    return FillerTurn(0) || FillerTurn(1) || AutoTurn(0) || AutoTurn(1);
}

bool FillerTurn(int side) {
    if (side < 0 || side > 1 || TeamSize(side) >= 3) return false;
    Phase ph = TeamPhase(side);
    if (ph == Phase::Assist && g_team[side].turn >= 0 && Filler(side, g_team[side].turn)) return true;
    return ph == Phase::Commit && Filler(side, 2);
}

Phase TeamPhase(int side) { return (side == 0 || side == 1) && g_wasInSelect ? g_team[side].phase : Phase::None; }

int AssistTurn(int side) {
    if (TeamPhase(side) != Phase::Assist || g_team[side].turn < 0) return -1;
    return Owner(side, g_team[side].turn);
}

bool LineupBoth() { return g_wasInSelect && g_lineupBoth; }
// The side's step in MvC2's speed menu (select sub-stage 3, its state 7 = FUN_14062A810): 2 = open, waiting for a button; -1 = not in it.
int SpeedStep(int side) {
    if (!g_wasInSelect || g_team[side & 1].phase != Phase::Done) return -1;
    __try {
        const uintptr_t st = State_();
        const uint8_t* mb = *Ptr<uint8_t*>(game::kModePtr);
        if (!st || !mb || mb[1] != 1 || mb[2] != 1 || mb[3] != 3) return -1;
        const uint8_t* rec = Ptr<uint8_t>(st + game::kCharRecBase + (side & 1) * game::kSideBlockStride);
        return rec[4] == 7 ? rec[6] : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// "Free Select" and this side, its picks locked, hasn't come out of the select yet (state 10 = finished): the speed menu is still
// to come or open. A lone player starts the other team's picks only after it, and the stage selector waits too (one press answered both).
bool SpeedFollows();
bool SpeedPending(int side) {
    const Phase ph = g_team[side & 1].phase;
    if ((ph != Phase::Commit && ph != Phase::Done) || g_s->preset || SpeedFollows()) return false;   // (a following match asks nobody)
    __try {
        const uintptr_t st = State_();
        const uint8_t* mb = *Ptr<uint8_t*>(game::kModePtr);
        return st && mb && mb[0x49] > 3 && mb[1] == 1 && mb[2] == 1 && mb[3] == 3 &&
               *Ptr<uint8_t>(st + game::kCharRecBase + (side & 1) * game::kSideBlockStride + 4) != 10;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool SpeedMenuOpen(int side) {
    if (SpeedStep(side) != 2 || SpeedFollows()) return false;
    for (int s = 0; s < 3; s++) if (input::Connected(Owner(side, s))) return true;
    return false;
}
// One speed for every match (TheSplitScreenGuy 2026-12-30: "everybody should use the same speed", "that speed menu should only show up for
// the first match, and then all the other matches should follow"). The menu belongs to the match that also chooses the stage
// (HostCell: match 1, or the first one with a real player); the others keep theirs hidden and take its speed. Kept for an
// all-CPU game. g_sharedSpeed (above Update): -1 until this select's speed is chosen.
int g_playersSpeed = -1;
bool SpeedFollows() { return SplitSelect() && Instance() != HostCell(); }
bool SpeedMenuHidden(int side) { return SpeedFollows() && SpeedStep(side) >= 0; }
int SpeedNow() {
    __try { return (*Ptr<uint8_t*>(game::kModePtr))[0x89] & 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 1; }
}
// Puts a speed in the menu (mode +0x89) and in what the match's start copies from the side records (+0x656).
void SetSpeed(int v) {
    __try {
        uint8_t* mb = *Ptr<uint8_t*>(game::kModePtr);
        const uintptr_t st = State_();
        if (!mb || !st) return;
        mb[0x89] = static_cast<uint8_t>(v);
        for (int q = 0; q < 2; q++) *Ptr<uint8_t>(st + game::kCharRecBase + q * game::kSideBlockStride + 0x656) = static_cast<uint8_t>(v);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
bool SpeedMenuWord(int side, uint32_t* word) {
    static int wait[kInstances][2] = {};
    int& n = wait[Instance()][side & 1];
    const int step = SpeedStep(side);
    const bool follows = SpeedFollows();
    if (step == 3 && !g_s->speedDone) {
        g_s->speedDone = true;
        if (!follows) g_sharedSpeed = SpeedNow();
        Logf("select: game speed chosen: %s (instance %d)", SpeedNow() ? "Turbo" : "Normal", Instance());
    }
    if (step != 2) { n = 0; return false; }
    uint32_t w = 0;
    bool any = false;
    if (!follows)
        for (int s = 0; s < 3; s++)   // (not the other team's players: they are still picking, with the same buttons)
            if (const int p = Owner(side, s); input::Connected(p)) { any = true; w |= input::Word(p); }
    if (n++ == 0) Logf("select: game speed menu (Free Select) open for side %d (instance %d%s)", side + 1, Instance(),
                       follows ? ", hidden: follows the first match" : any ? "" : ", no players");
    if (follows) {
        if (g_sharedSpeed < 0) { n = 1; *word = 0; return true; }
        SetSpeed(g_sharedSpeed);
    } else if (any) g_playersSpeed = SpeedNow();
    else if (g_playersSpeed >= 0) SetSpeed(g_playersSpeed);
    // the chosen speed stays (Turbo 1 until somebody changes it): 1 s for a team without players, else 20 s without an answer
    const int limit = follows ? 4 : any ? 1200 : 60;
    if (n > limit) w = (n - limit) % 20 < 4 ? uint32_t(game::kLK) : 0;
    *word = w & ~0x0008u;
    return true;
}
bool Managed(int side) {
    Phase ph = TeamPhase(side);
    return ph == Phase::Chars || ph == Phase::Assist || ph == Phase::Colors || ph == Phase::Commit;
}

}  // namespace vsel
