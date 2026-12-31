// Collection game-select screen (uUiSelGame): adds "Marvel Vs. Capcom 2: Party Edition" to the Game
// list, right after MvC2 (â€¦ MvC, MvC2, MvC2 Party Edition, Punisher). Choosing it launches MvC2 with
// the mod; plain MvC2 launches vanilla.
//
// How: the class's update function (vtable slot 8) and init function (slot 5) are wrapped by
// swapping the vtable entries (data only, no code patching). The game list cursor IS the game id
// (obj+0x338, 0..6), so the extra entry is virtual: the object keeps game 5 (MvC2 tile highlighted)
// and g_virt says "Party Edition". Moving right from MvC2 (5 -> 6) is turned into "Party Edition";
// moving left from it (5 -> 4) into plain MvC2; Punisher moving left lands on Party Edition.
// Party Edition is English only (version row length 1).
// Object fields (see NOTES.md "Game select"): +8 state byte, +9 sub-step, +0x330 row, +0x338 game,
// +0x33C version, +0x34C version-row length. app+0x1AC = game, app+0x1B0 = version.
#include "selgame.h"
#include "tourney.h"

#include <windows.h>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include "assign.h"
#include <algorithm>
#include <vector>
#include "cursor.h"
#include "game.h"
#include "input.h"
#include "menuovl.h"
#include "selui.h"
#include "sprdata.h"
#include <cctype>
#include <cmath>
#include <string>

namespace selgame {
namespace {

constexpr uintptr_t kVtable     = 0x1408ED3E0;
constexpr uintptr_t kOrigUpdate = 0x1400ACCD0;   // slot 8
constexpr uintptr_t kOrigInit   = 0x1400AD5F0;   // slot 5
constexpr uintptr_t kSetText    = 0x140079FC0;   // (obj, element id, 8, const char*)
constexpr uintptr_t kRedraw     = 0x1400AD790;   // (obj) row texts
constexpr uintptr_t kVerFlags   = 0x1400ADBF0;   // (obj, dir) version flag highlight
constexpr uintptr_t kAppPtr     = 0x140ACD3A8;
constexpr int kMvc2 = 5, kNext = 6, kPrev = 4;
constexpr int kElemTitle = 4;
constexpr int kPartyVer = 1;                     // version index 1 = English (0 = Japanese)
// 8-tile carousel (menu.arc built by src\tools\carousel8.py): ring index of each game, Party = 6.
constexpr uintptr_t kSeqHide = 0x140A5B100, kSeqMove = 0x140A5B120, kSeqIdle = 0x140A5B140;  // [game]
constexpr uintptr_t kPlaySeq = 0x14007B350;      // (obj, element id, sequence id)
constexpr uint32_t kSeqR = 0xF424A, kSeqL = 0xF4254, kSeqG = 0xF425E;   // R01 / L01 / G01
constexpr int kRing = 8, kPartyRing = 6;
const uint32_t kCarousel[2] = {3, 0xF};          // carousel element per version (0 Japanese, 1 English)
bool g_ring8 = false;                            // installed menu.arc has the 8-tile carousel (game_select_8)
bool SetRing(bool eight);                        // picks the 8-tile (offline) or the game's own carousel

using ObjFn = void (*)(uint8_t*);
using ObjIntFn = void (*)(uint8_t*, int);
using PlayFn = void (*)(uint8_t*, uint32_t, uint32_t);
using SetTextFn = uint32_t (*)(uint8_t*, uint64_t, uint32_t, const char*);

volatile LONG g_installed = 0;
volatile LONG g_choice = -1;      // -1 nothing launched from the menu yet, 0 vanilla, 1 party
volatile LONG g_vsMode = -1;      // Versus sub-mode of the last Party Edition launch (-1 none)
volatile LONG g_losers = 0;  // the launched Losers Bracket value
volatile LONG g_robin = 0, g_oneByOne = 0, g_repick = 0;   // ... its Format is Round Robin, its Matches One at a Time
volatile LONG g_tourney = 0; // the launched Tournament value (1 = Knockout, Simultaneous 3 vs 3 only)
volatile LONG g_ratio = 0;   // the launched Ratio value (1 = Auto, uneven teams only)
// Any other mode or game starts: neither the Versus mode nor its ratio stays.
void LeaveVersus() { InterlockedExchange(&g_vsMode, -1); InterlockedExchange(&g_ratio, 0); InterlockedExchange(&g_tourney, 0); InterlockedExchange(&g_losers, 0); }
volatile LONG g_launches = 0;     // Versus / Training launches from the settings panel
volatile LONG g_launchSerial = 0; // every MvC2 launch from the offline Select Game screen
volatile LONG g_sessionVanilla = 0;   // party.cpp: this MvC2 session didn't start from Select Game / was online
volatile LONG g_arcade = 0;        // the last Party Edition launch was Arcade (through the Arcade Settings)
volatile LONG g_arcBrawlLive = 0;  // party.cpp: an arcade Team Brawl fight is on (not the Abyss boss match)
bool g_virt = false;              // "Party Edition" is the selected list entry
bool g_lastParty = true;          // remembered across visits to the menu (default: Party Edition)
void (*g_log)(const char*) = nullptr;

int&  I32(uint8_t* o, size_t off) { return *reinterpret_cast<int*>(o + off); }
uint8_t* App() { return *reinterpret_cast<uint8_t**>(kAppPtr); }

int g_savedVer = 0;               // the player's version choice for the other games, kept while on Party

void SetVersion(uint8_t* o, int v) {
    I32(o, 0x33C) = v;
    if (uint8_t* app = App()) I32(app, 0x1B0) = v;
}

void Redraw(uint8_t* o, int dir = 0) {
    reinterpret_cast<ObjIntFn>(kVerFlags)(o, dir);   // carousel rotation (dir > 0: right) + flags
    reinterpret_cast<ObjFn>(kRedraw)(o);
}

// Rotate the carousel onto the Party Edition tile (ring index 6): R06 when moving right, L02 left.
void PlayParty(uint8_t* o, int dir) {
    if (!g_ring8) return;
    auto play = reinterpret_cast<PlayFn>(kPlaySeq);
    play(o, kCarousel[kPartyVer], dir > 0 ? kSeqR + kPartyRing - 1 : kSeqL + (kRing - kPartyRing) - 1);
    play(o, kCarousel[kPartyVer ^ 1], kSeqG + kPartyRing);
}

void ShowParty(uint8_t* o) {                 // every frame while Party Edition is selected
    I32(o, 0x33C) = kPartyVer;               // English
    I32(o, 0x34C) = 1;                       // no version choice
    if (uint8_t* app = App()) I32(app, 0x1B0) = kPartyVer;
    reinterpret_cast<SetTextFn>(kSetText)(o, kElemTitle, 8, "Marvel Vs. Capcom 2: Party Edition");
}

void EnterParty(uint8_t* o, int verBefore, int dir) {
    g_virt = true;
    g_savedVer = verBefore & 1;
    I32(o, 0x338) = kMvc2;                   // undo the game's move to a neighbour, stay on MvC2
    if (uint8_t* app = App()) I32(app, 0x1AC) = kMvc2;
    SetVersion(o, kPartyVer);
    I32(o, 0x34C) = 1;
    Redraw(o);
    PlayParty(o, dir);
}

void LeaveParty(uint8_t* o, bool stayOnMvc2, int dir) {
    g_virt = false;
    if (stayOnMvc2) {
        I32(o, 0x338) = kMvc2;
        if (uint8_t* app = App()) I32(app, 0x1AC) = kMvc2;
        I32(o, 0x34C) = 2;
    }
    SetVersion(o, g_savedVer);
    Redraw(o, dir);
}

void UpdateInner(uint8_t* o) {
    int state = o[8];
    int prevGame = I32(o, 0x338);
    int prevVer = I32(o, 0x33C);
    bool prevVirt = g_virt && prevGame == kMvc2;
    if (prevVirt) { I32(o, 0x33C) = kPartyVer; I32(o, 0x34C) = 1; }
    else g_savedVer = prevVer & 1;
    reinterpret_cast<ObjFn>(kOrigUpdate)(o);
    if (prevGame != kMvc2 && state != 7 && o[8] == 7) {    // another game starts: nothing of the last Party launch stays
        InterlockedExchange(&g_choice, 0);
        LeaveVersus();
        InterlockedExchange(&g_arcade, 0);
        InterlockedExchange(&g_arcBrawlLive, 0);
        if (g_log) g_log("game select: another game launched -> Party Edition off");
    }
    if (prevGame == kMvc2 && state != 7 && o[8] == 7) {    // state 7 = launching (direct or via Mode popup)
        InterlockedExchange(&g_choice, prevVirt ? 1 : 0);
        InterlockedIncrement(&g_launchSerial);
        if (state != 3) LeaveVersus();  // direct launch (F1 Training etc.): no Versus mode
        if (state != 3 || !prevVirt) { InterlockedExchange(&g_arcade, 0); InterlockedExchange(&g_arcBrawlLive, 0); }   // (not Party Edition Arcade)
        if (g_log) g_log(prevVirt ? "game select: MvC2 Party Edition" : "game select: MvC2 vanilla");
    }
    int game = I32(o, 0x338);
    if (game != prevGame && o[8] == 1) {
        if (g_log) {
            char b[96];
            wsprintfA(b, "game select: %d -> %d (party %d), ver %d -> %d", prevGame, game, prevVirt ? 1 : 0,
                      prevVer, I32(o, 0x33C));
            g_log(b);
        }
        if (prevGame == kMvc2 && !prevVirt && game == kNext) EnterParty(o, prevVer, 1);
        else if (prevGame == kNext && game == kMvc2) EnterParty(o, prevVer, -1);
        else if (prevVirt && game == kPrev) LeaveParty(o, true, -1);
        else if (prevVirt) LeaveParty(o, false, game == kNext ? 1 : -1);
    }
    if (I32(o, 0x338) != kMvc2) g_virt = false;
    if (o[8] == 1) g_lastParty = g_virt;
    if (g_virt) {
        bool redraw = I32(o, 0x33C) != kPartyVer;     // version row touched: keep it on English
        ShowParty(o);
        if (redraw) { Redraw(o); ShowParty(o); }
    }
}

// Online Play's High Score Challenge opens this same Select Game screen; there app +0xD0320 (and +0xD0350)
// is 1 (0 when it comes from Offline Play). Party Edition is offline only: no entry, no counted launch.
constexpr size_t kAppOnlineSelect = 0xD0320;
bool OnlineSelect() {
    uint8_t* app = App();
    return app && *reinterpret_cast<uint8_t*>(app + kAppOnlineSelect) != 0;
}

void UpdateOnline(uint8_t* o) {
    int state = o[8];
    int prevGame = I32(o, 0x338);
    g_virt = false;
    reinterpret_cast<ObjFn>(kOrigUpdate)(o);
    if (prevGame == kMvc2 && state != 7 && o[8] == 7) {   // an online-context launch: vanilla
        InterlockedExchange(&g_choice, 0);
        LeaveVersus();
        InterlockedExchange(&g_arcade, 0);
        InterlockedExchange(&g_arcBrawlLive, 0);
        if (g_log) g_log("game select: MvC2 launched from Online Play (High Score Challenge) -> vanilla");
    }
}

void Update(uint8_t* o) {
    __try { if (OnlineSelect()) UpdateOnline(o); else UpdateInner(o); }
    __except (EXCEPTION_EXECUTE_HANDLER) { reinterpret_cast<ObjFn>(kOrigUpdate)(o); }
}

// Tests: <game>\party_select.flag (next to dinput8.dll) = open the game list on a given entry, whatever was
// played last (the carousel opens on the last game launched, so fixed Left / Right presses landed on other
// games). Content: empty or "party" = MvC2 Party Edition; "0".."6" = that game (0 X-Men COTA, 1 MSH, 2 XvSF,
// 3 MSHvSF, 4 MvC, 5 MvC2 vanilla, 6 Punisher). Returns -1 (no flag), 0..6, or 7 = Party Edition.
constexpr int kTestParty = 7;
int TestFlagGame() {
    wchar_t p[MAX_PATH] = {};
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&TestFlagGame), &self);
    if (!self || !GetModuleFileNameW(self, p, MAX_PATH)) return -1;
    wchar_t* cut = wcsrchr(p, L'\\');
    if (!cut) return -1;
    wcscpy_s(cut + 1, MAX_PATH - (cut + 1 - p), L"party_select.flag");
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return -1;
    char b[16] = {};
    DWORD n = 0;
    ReadFile(f, b, sizeof(b) - 1, &n, nullptr);
    CloseHandle(f);
    for (DWORD i = 0; i < n; i++)
        if (b[i] >= '0' && b[i] <= '6') return b[i] - '0';
    return kTestParty;   // empty / "party" / anything else
}

void Init(uint8_t* o) {
    const bool onlineBefore = OnlineSelect();
    const int want = onlineBefore ? -1 : TestFlagGame();
    // The test flag's game goes into app +0x1AC before the init, which places the carousel from it.
    if (want >= 0) { if (uint8_t* app = App()) I32(app, 0x1AC) = want == kTestParty ? kMvc2 : want; }
    // The init loads the layout and reads the carousel tables: pick the offline (8-tile, Party Edition) or
    // the game's own carousel first.
    __try { if (g_ring8) SetRing(!onlineBefore); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    reinterpret_cast<ObjFn>(kOrigInit)(o);
    __try {
        g_virt = false;
        bool online = OnlineSelect();
        if (g_log) g_log(online ? "game select: opened from Online Play (no Party Edition)" : "game select: opened from Offline Play");
        const int game = want == kTestParty ? kMvc2 : want;
        if (!online && want >= 0) {
            if (I32(o, 0x338) != game) {
                I32(o, 0x338) = game;
                if (uint8_t* app = App()) I32(app, 0x1AC) = game;
                Redraw(o);
            }
            if (g_log) {
                char b[64];
                wsprintfA(b, "game select: test flag - opened on %s %d", want == kTestParty ? "party" : "game", game);
                g_log(b);
            }
        }
        const bool party = want == kTestParty || (want < 0 && g_lastParty);
        if (!online && party && I32(o, 0x338) == kMvc2) EnterParty(o, I32(o, 0x33C), -1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// ---- Mode popup (Arcade / Versus / Training): Versus sub-modes for Party Edition -------------------
// The popup is its own UI object (vtable 0x1408ED618, size 0x370, layout ui\1_menu\11_option\option_2),
// created by uUiSelGame state 3. It shows ONE item with < > arrows (instance 0x1E = i_listS00, text
// object 0xF = txt_msg01). Object: +8 state (1 input, 2 confirmed -> launch, 4 back), +9 sub-step,
// +0x338 cursor, +0x33C item count, +0x340 + i*4 item type (0 Arcade, 1 Versus, 2 Training; message
// 0xA6A + type). FUN_1400AE180(obj) redraws the item for the cursor.
//
// With Party Edition selected, confirming Versus turns the popup into a "Versus Settings" list window
// (the same layout's list rows i_list00.., as the collection's Game Settings screen uses them): up/down
// picks a row, left/right changes its value, confirm launches Versus as usual (the popup's cursor is still
// on Versus), back returns to the Arcade / Versus / Training item. The choices are only stored so far
// (VersusMode / MatchType / Screens); the modes behind Match Type and Screens are not built yet.
//
// List machinery of the UI base class (option_2): window kind [obj+0x2E0] = row count 1..8 (11 = the
// one-item popup); FUN_140078510(obj, rows, title msg, label msgs | null) sets kind, title, labels and
// the window frame; FUN_14007A1C0(obj, anim) plays a root animation, the kind's open animation is
// [0x140A50BE0 + kind*4]; row r = instance [0x140A50BB0 + r*4] (i_list00..07), label = object 7, value
// = object 8 (FUN_14007B700); FUN_14007B3A0(obj, row, 0 DEFAULT / 1 SELECT / 2 DECIDE) = row highlight;
// FUN_1400797D0(obj, int* cur, min, max, 3, 0) = up/down (FUN_140079400 = left/right).
constexpr uintptr_t kModeVtable     = 0x1408ED618;
constexpr uintptr_t kModeOrigUpdate = 0x1400ADED0;   // slot 8
constexpr uintptr_t kModeShowItem   = 0x1400AE180;   // (obj)
constexpr uintptr_t kSelectLR       = 0x140079400;   // (obj, int* cur, min, max, sound kind) -> dir
constexpr uintptr_t kSelectUD       = 0x1400797D0;   // (obj, int* cur, min, max, sound kind, invert) -> dir
constexpr uintptr_t kListBuild      = 0x140078510;   // (obj, rows, title msg, const u32* label msgs)
constexpr uintptr_t kPlayRoot       = 0x14007A1C0;   // (obj, root animation id)
constexpr uintptr_t kRowState       = 0x14007B3A0;   // (obj, row, 0 / 1 / 2)
constexpr uintptr_t kRowInst        = 0x140A50BB0;   // u32[8]
constexpr uintptr_t kShowObj        = 0x14007A170;   // (obj, instance, object id, bool visible)
using ShowObjFn = void (*)(uint8_t*, uint32_t, uint32_t, uint8_t);
constexpr uintptr_t kKindOpenAnim   = 0x140A50BE0;   // u32[kind]
constexpr uint32_t kTxtLabel = 7, kTxtValue = 8;
constexpr uint32_t kKindPopup = 11;
constexpr int kTypeArcade = 0, kTypeVersus = 1, kTypeTraining = 2;
bool g_training = false;          // the settings list was opened from Training (title only)

struct VsMode { int left, right; const char* label; };
const VsMode kVsModes[] = {
    {1, 1, "1 vs 1"}, {2, 2, "2 vs 2"}, {3, 3, "3 vs 3"},
    {3, 3, "Hero Clash"},   // free-for-all, 6 players (not built yet: loads + plays as 3 vs 3 for now)
    {1, 2, "1 vs 2"}, {1, 3, "1 vs 3"}, {2, 3, "2 vs 3"},
    {3, 3, "Tournament"},   // six players, three matches at once (tourney.h); launches as a Simultaneous 3 vs 3
    {3, 3, "Boss Clash"},   // one boss with super armor against the five others (2026-12-30); launches as a Hero Clash
};
constexpr int kVsHeroClash = 3, kVsTournament = 7, kVsBossClash = 8;
constexpr int kVsOrder[] = {0, 1, 2, kVsHeroClash, kVsBossClash, kVsTournament, 4, 5, 6};   // left / right on the Players row (TheSplitScreenGuy: Tournament next to Hero Clash)
constexpr int kVsCount = sizeof(kVsModes) / sizeof(kVsModes[0]);
constexpr int kVsDefault = 2;                        // 3 vs 3 = the classic party mode

// The settings rows. Values and help lines per value; add a row here to add a setting (up to 8).
struct Setting {
    const char* label;
    const char* values[9];
    const char* help[9];
    int count, def;
};
const Setting kSettings[] = {
    {"Players",
     {"1 vs 1", "2 vs 2", "3 vs 3", "Hero Clash", "1 vs 2", "1 vs 3", "2 vs 3", "Tournament", "Boss Clash"},
     {"How many players are on each team.", nullptr, nullptr,
      "Free-for-all: up to 6 heroes, everyone fights everyone.", nullptr, nullptr, nullptr,
      "Six fighters, one champion. CPUs take the empty seats.",
       "One boss with super armor against up to five heroes."}, kVsCount, kVsDefault},
    {"Match",
     {"Tag Team", "Simultaneous", "Team Play"},
     {"One tag-team match.",
      "Every pair of players fights its own match, all at the same time.",   // help lines: <= ~65 chars
      "Everyone on screen at once, two teams, no tagging."},
     3, 0},
    {"Assist Calls",
     {"On-screen Player", "Each Player"},
     {"The on-screen player calls every assist.",
      "Off-screen teammates call assists with A / B / Y (LK / HK / HP)."},
     2, 1},
    {"Heroes per Player",
     {"1 Hero", "2 Heroes", "3 Heroes"},
     {"Each player picks 1 hero.",
      "Each player picks 2 heroes.",
      "Each player picks 3 heroes."},
     3, 0},
    {"Screens",
     {"1 Monitor", "2 Monitors"},   // (2026-12-15: 2 Monitors built, monitors.cpp; "3 Monitors" dropped)
     {"Simultaneous on one screen: split screen.",
      "Match 1 on this screen, the other matches on your second monitor."},
     2, 0},
    {"CPU Opponents",
     {"Player Picked", "Random"},
     {"A player picks the CPU fighters' characters and skins.",
      "CPU fighters get a random character, assist and skin."},
     2, 0},
    // (An "Abyss Teams" row, Boss Chain / Tag Team, was here on 2026-12-14; TheSplitScreenGuy dropped it the same day:
    // Abyss teams always tag and call assists. Boss Chain stays for tests only: [debug] abyssTag=0.)
    {"Lives",   // Hero Clash only (TheSplitScreenGuy 2026-12-10): K.O.'d heroes come back after 5 s while they have lives left
     {"1 Life", "2 Lives", "3 Lives", "4 Lives", "5 Lives"},
     {"One life: a K.O. puts the hero out.",
      "A K.O.'d hero comes back after 5 seconds, once.",
      "A K.O.'d hero comes back after 5 seconds, up to 2 times.",
      "A K.O.'d hero comes back after 5 seconds, up to 3 times.",
      "A K.O.'d hero comes back after 5 seconds, up to 4 times."},
     5, 0},
    {"Ratio",   // uneven Tag Team and Team Play matches only (2026-12-29): party.cpp clash::RatioScale does the health
     {"Off", "Auto"},
     {"Every hero has the normal amount of health.",
      "The smaller team gets more health: 1v3 x3, 1v2 x2, 2v3 x1.5."},
     2, 0},
    {"Losers Bracket",   // (Players = Tournament only)
     {"Off", "On"},
     {"One lost fight and you are out.",
      "The losers of round 1 play on, next to the semifinal and the final."},
     2, 0},
    {"Format",   // (Players = Tournament only, like the next one; TheSplitScreenGuy 2026-12-29)
     {"Knockout", "Round Robin"},
     {"Lose and you are out: round 1, a semifinal and a final.",
      "Everyone fights everyone, 15 fights. The most wins takes it."},
     2, 0},
    {"Matches",
     {"Simultaneous", "One at a Time"},
     {"Up to three fights run at the same time.",
      "Every fight has the whole screen to itself."},
     2, 0},
    {"Teams",   // (Round Robin only)
     {"Same All Tournament", "New Each Round"},
     {"Pick once and keep that team for all five rounds.",
      "Everyone picks again before each of the five rounds."},
     2, 0},
    {"Timer",   // every Versus mode (TheSplitScreenGuy 2026-12-30: the collection only has a timer speed); party.cpp HoldTimer
     {"Normal", "Infinite"},
     {"The round timer runs as usual.",
      "The round timer stays at 99: fight until a K.O."},
     2, 0},
};
constexpr int kMatchSimultaneous = 2;   // MatchType() value (0 Classic, 1 Player Assists, 2 Simultaneous)
constexpr int kRows = sizeof(kSettings) / sizeof(kSettings[0]);
// Each row only depends on the rows above it (TheSplitScreenGuy 2026-11-20): Match on Players, Assist Calls on both,
// Heroes on Players + Match, Screens on Match, so a change never alters a row higher up. The old single
// "Match Type" row was split in two (TheSplitScreenGuy): how the match is played, and who calls assists in it.
enum { kRowTeams, kRowMatch, kRowAssists, kRowFighters, kRowScreens, kRowCpu, kRowLives, kRowRatio, kRowLosers, kRowFormat, kRowSeries, kRowRepick, kRowTimer };   // kRowFighters = "Heroes per Player"
constexpr int kMatchRowSimul = 1;   // Match row value "Simultaneous"
constexpr int kMatchRowTeamPlay = 2;   // "Team Play" (future-work item 27): the Hero Clash fight with team rules

using SelectFn = int (*)(uint8_t*, int*, int, int, int);
using SelectUDFn = int (*)(uint8_t*, int*, int, int, int, int);
using ListBuildFn = void (*)(uint8_t*, uint32_t, uint32_t, const uint32_t*);
using PlayRootFn = void (*)(uint8_t*, uint32_t);
using RowStateFn = void (*)(uint8_t*, int, uint32_t);

int g_val[kRows] = {kVsDefault, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};   // remembered across visits (Players, Match, Assist Calls, Heroes, Screens, CPU, Lives, Ratio)
bool BossChosen() { return g_val[kRowTeams] == kVsBossClash; }
bool ClashChosen() { return g_val[kRowTeams] == kVsHeroClash || BossChosen(); }   // (Boss Clash runs as a Hero Clash)
bool TourneyChosen() { return g_val[kRowTeams] == kVsTournament; }   // (always Simultaneous; the Match row is hidden and keeps its value)
bool KnockoutChosen() { return TourneyChosen() && g_val[kRowFormat] == 0; }
bool SimulChosen() { return TourneyChosen() || g_val[kRowMatch] == kMatchRowSimul; }
bool TeamPlayChosen() { return g_val[kRowMatch] == kMatchRowTeamPlay && !ClashChosen() && !TourneyChosen(); }
// The three match types the rest of the mod knows: 0 Classic, 1 Player Assists, 2 Simultaneous.
int MatchTypeOf() { return SimulChosen() ? kMatchSimultaneous : g_val[kRowAssists]; }
int g_row = 0;
bool g_vsOpen = false;            // the popup currently shows the settings list
uint8_t* g_vsObj = nullptr;       // popup object the state above belongs to
volatile LONG g_matchType = 1, g_screens = 1, g_fighters = 0, g_cpuRandom = 0, g_lives = 1, g_abyssTag = 0;
volatile LONG g_bossSet[kBossSetN] = {100, 150, 200, 0, 1, 0, 10, 10, 300};   // size, damage, meter (percent), blocking, armor (4), health (percent): the boss screen after the picks (vsel BossUpdate)
volatile LONG g_bossSeats = 5;   // BossChallengers()
volatile LONG g_infTimer = 0;    // InfiniteTimer()
volatile LONG g_boss = 0;       // Boss Clash (set with the Controllers screen already: it always has six seats)
volatile LONG g_teamPlay = 0;   // Team Play launch: its fighter count (3..6), 0 = not Team Play
volatile LONG g_teamSize[2] = {3, 3};   // Team Play: heroes on team 1 (side 0, records 0 2 4) / team 2 (side 1, records 1 3 5)
volatile LONG g_livesLeft[6] = {};   // Hero Clash: lives each record still has after the current one (party.cpp clash)

// ---- Arcade Settings (TheSplitScreenGuy 2026-12-19: Party Edition Arcade co-op) ---------------------------------------
// Confirming Arcade on Party Edition opens this list (same window as Versus Settings), then the Controllers
// screen with Team 1 only (Team 2 is the arcade's CPU team). Rows never hide; rows that don't apply grey out.
const Setting kArcSettings[] = {
    {"Players",
     {"1 Player", "2 Players", "3 Players"},
     {"One player runs the whole team of 3 heroes.",
      "Two players on one team (player 1 also runs the third hero).",
      "Three players on one team, one hero each."},
     3, 0},
    // Heroes (TheSplitScreenGuy 2026-12-19, session arcade-hero-count): how many heroes the player team takes in, always against the
    // CPU's 3. Never fewer than Players (one hero each at least). Slots past it are the Versus "filler" picks: entered by
    // the mod and kept at 0 health in every match (party.cpp KillFillers), so the team is out when its real heroes are.
    {"Heroes",
     {"1 Hero", "2 Heroes", "3 Heroes"},
     {"Your team takes 1 hero against the CPU's 3.",
      "Your team takes 2 heroes against the CPU's 3.",
      "Your team takes 3 heroes against the CPU's 3 (classic)."},
     3, 2},
    {"Match",
     {"Tag Team", "Team Brawl"},
     {"Classic arcade: one hero on screen, tag your partners in.",
      "All heroes at once vs the CPU team; Abyss comes one at a time."},
     2, 0},
    {"Assist Calls",
     {"On-screen Player", "Each Player"},
     {"The on-screen player calls every assist.",
      "Off-screen teammates call assists with A / B / Y (LK / HK / HP)."},
     2, 1},
    {"Stages",
     {"Random Stages", "Arcade Order"},
     {"Each match on a random stage; the final stage stays the game's.",
      "The arcade's own stage order, on the rebuilt MvC2 stages."},
     2, 0},
    {"Stage Pool",
     {"MvC2 Stages", "All Stages", "Favorites"},
     {"The rebuilt MvC2 stages (the MVC2 tab).",
      "MvC2, the other games' and the custom stages.",
      "The stages starred in the stage selector (none: MvC2 Stages)."},
     3, 0},
    {"Ratio",   // 1 or 2 heroes only (TheSplitScreenGuy 2026-12-30: "the same thing that we did for uneven versus matches")
     {"Off", "Auto"},
     {"Every hero has the normal amount of health.",
      "Your smaller team gets more health: 1 hero x3, 2 heroes x1.5."},
     2, 0},
};
enum { kArcPlayers, kArcHeroes, kArcMatch, kArcAssists, kArcStages, kArcPool, kArcRatio };
constexpr int kArcRows = sizeof(kArcSettings) / sizeof(kArcSettings[0]);
int g_arcVal[kArcRows] = {0, 2, 0, 1, 0, 0, 0};
volatile LONG g_arcHeroes = 3;     // the launched Heroes value (1..3)
bool g_arcLoaded = false;          // read from party.ini [arcade] once
int g_arcRow = 0;
bool g_arcOpen = false;            // the popup currently shows the Arcade Settings list
volatile LONG g_arcPlayers = 1, g_arcBrawl = 0, g_arcStages = 0, g_arcPool = 0;
int g_decideRow = 0;               // list row that plays DECIDE when the launch goes on

// Popup title: FUN_14007ACF0(obj, msg id) = FUN_14007A950(obj, [obj+0x2E4], tblA[[obj+0x2E0]],
// tblB[[obj+0x2E0]], text). Help line (bottom bar): FUN_140050030(app, text), which FUN_14004FF10(app, msg)
// calls inside app+8's critical section when app+0x30 or [0x142EBCC40] is set.
constexpr uintptr_t kTitleText = 0x14007A950, kTitleMsg = 0x14007ACF0;
constexpr uintptr_t kTitleTblA = 0x140A50A28, kTitleTblB = 0x140A50A68;
constexpr uint32_t kMsgModeTitle = 0xA68;
constexpr uintptr_t kHelpText = 0x140050030, kHelpLockFlag = 0x142EBCC40;
using TitleFn = void (*)(uint8_t*, uint32_t, uint32_t, uint32_t, const char*);
using TitleMsgFn = void (*)(uint8_t*, uint32_t);
using HelpFn = void (*)(uint8_t*, const char*);

void SetTitle(uint8_t* o, const char* text) {
    uint32_t k = *reinterpret_cast<uint32_t*>(o + 0x2E0);
    if (k >= 16) return;
    reinterpret_cast<TitleFn>(kTitleText)(o, *reinterpret_cast<uint32_t*>(o + 0x2E4),
                                          reinterpret_cast<const uint32_t*>(kTitleTblA)[k],
                                          reinterpret_cast<const uint32_t*>(kTitleTblB)[k], text);
}

void SetHelp(const char* text) {
    uint8_t* app = App();
    if (!app) return;
    bool lock = app[0x30] != 0 || *reinterpret_cast<uint8_t*>(kHelpLockFlag) != 0;
    auto* cs = reinterpret_cast<CRITICAL_SECTION*>(app + 8);
    if (lock) EnterCriticalSection(cs);
    reinterpret_cast<HelpFn>(kHelpText)(app, text);
    if (lock) LeaveCriticalSection(cs);
}

uint32_t RowInst(int r) { return reinterpret_cast<const uint32_t*>(kRowInst)[r]; }

// Rows that don't apply to the current choices are greyed out (the row's DISABLE state) and skipped by
// the cursor: Screens only matters for Simultaneous, Assist Calls only for a tag-team match with teammates.
constexpr uint32_t kSeqRowDisable = 7;
constexpr uint32_t kElemLogo = 27;               // i_logo (collection logo of the Game Settings layout)
constexpr int kTeams1v1 = 0, kTeams2v2 = 1, kTeams3v3 = 2;
bool ValueAllowed(int r, int v);
bool Uneven(int mode) { return mode >= 0 && mode < kVsCount && kVsModes[mode].left != kVsModes[mode].right; }
// Ratio: uneven teams in Tag Team or Team Play (Simultaneous needs even teams).
bool RatioApplies() { return Uneven(g_val[kRowTeams]) && !SimulChosen(); }
bool RowEnabled(int r) {
    if (r == kRowLosers) return KnockoutChosen();
    if (r == kRowFormat || r == kRowSeries) return TourneyChosen();
    if (r == kRowRepick) return TourneyChosen() && g_val[kRowFormat] == 1;
    if (TourneyChosen() && (r == kRowMatch || r == kRowAssists || r == kRowScreens)) return false;   // (its rounds use one screen)
    // Hero Clash (TheSplitScreenGuy): no Match, Assist Calls or Screens choice - it is its own match type.
    if (ClashChosen() && (r == kRowMatch || r == kRowAssists || r == kRowScreens)) return false;
    // Heroes per Player is greyed out where only 1 hero fits (TheSplitScreenGuy): there is nothing to choose.
    if (r == kRowFighters) return ValueAllowed(kRowFighters, 1);
    // Match: nothing to choose in 1 vs 1 (uneven teams still have Team Play).
    if (r == kRowMatch) return ValueAllowed(kRowMatch, kMatchRowSimul) || ValueAllowed(kRowMatch, kMatchRowTeamPlay);
    // Assist Calls: nobody else calls assists in 1 vs 1, and Simultaneous has its own rules.
    if (r == kRowAssists) return !SimulChosen() && !TeamPlayChosen() && g_val[kRowTeams] != kTeams1v1;
    // Lives: Hero Clash only.
    if (r == kRowLives) return g_val[kRowTeams] == kVsHeroClash;
    if (r == kRowRatio) return RatioApplies();
    // CPU Opponents: Training's dummy is always the player's pick.
    if (r == kRowCpu) return !g_training;
    return r != kRowScreens || SimulChosen();
}

// Values that don't apply to the current choices are skipped by left/right: Simultaneous needs equal
// teams of 2 or 3 (one match per pair of players); 1 vs 1 has no teammates, so the on-screen player calls.
int BiggestTeam() {
    int t = g_val[kRowTeams];
    if (t < 0 || t >= kVsCount) return 3;
    return kVsModes[t].left > kVsModes[t].right ? kVsModes[t].left : kVsModes[t].right;
}
bool ValueAllowed(int r, int v) {
    if (r == kRowTeams && (v == kVsTournament || v == kVsBossClash)) return !g_training;
    if (r == kRowMatch && (TourneyChosen() || BossChosen())) return true;   // (hidden: kept for the other modes)
    // Heroes per Player: an MvC2 team holds 3 fighters, so players x heroes must fit (1 vs 1: 1-3 heroes,
    // bigger teams: 1). Simultaneous gives every pair its own match: 1-3 always.
    if (r == kRowFighters && TeamPlayChosen()) return v == 0;   // Team Play: one hero each
    if (r == kRowFighters && !SimulChosen()) return BiggestTeam() * (v + 1) <= 3;
    if (r == kRowMatch && v == kMatchRowSimul) return g_val[kRowTeams] == kTeams2v2 || g_val[kRowTeams] == kTeams3v3;
    // Team Play: any two teams with more than one hero in all (2 vs 2, 3 vs 3, 1 vs 2, 1 vs 3, 2 vs 3; TheSplitScreenGuy 2026-12-10)
    if (r == kRowMatch && v == kMatchRowTeamPlay) return g_val[kRowTeams] != kTeams1v1 && g_val[kRowTeams] != kVsHeroClash;
    if (r == kRowAssists && g_val[kRowTeams] == kTeams1v1) return v == 0;
    return true;
}

// After a Teams change: move values that are no longer allowed to the first allowed one.
void FixValues(uint8_t* o);

// Rows on screen (TheSplitScreenGuy 2026-12-10 / 2026-12-15: hidden, not greyed): Lives only for Hero Clash; Hero Clash
// hides Match, Assist Calls, Heroes per Player and Screens. g_vis[slot] = the setting shown in list slot `slot`;
// g_row stays a setting index (kRow*), SlotOf maps it to its slot (-1 = hidden).
int g_vis[kRows] = {0, 1, 2, 3, 4, 5};
int g_shownRows = 6;
// Screens (TheSplitScreenGuy 2026-12-19): only offered when Windows sees a second screen (not on the Steam Deck or a one-monitor
// PC). The chosen value is kept; a launch on one screen plays as "1 Monitor".
bool OneScreen() { return GetSystemMetrics(SM_CMONITORS) < 2; }
bool RowShown(int r) {
    if (r == kRowScreens && OneScreen()) return false;
    if (r == kRowRatio) return RatioApplies();
    if (r == kRowLosers) return KnockoutChosen();
    if (r == kRowFormat || r == kRowSeries) return TourneyChosen();
    if (r == kRowRepick) return TourneyChosen() && g_val[kRowFormat] == 1;
    if (r == kRowTimer) return !g_training;
    if (TourneyChosen()) return r == kRowTeams || r == kRowFighters || r == kRowCpu;
    if (BossChosen()) return r == kRowTeams || r == kRowCpu;   // (one life each)
    if (g_val[kRowTeams] == kVsHeroClash)
        return r != kRowMatch && r != kRowAssists && r != kRowFighters && r != kRowScreens;
    return r != kRowLives;
}
int ShownRows() { int n = 0; for (int r = 0; r < kRows; r++) n += RowShown(r) ? 1 : 0; return n; }
bool VisChanged() {
    if (ShownRows() != g_shownRows) return true;
    for (int i = 0; i < g_shownRows; i++) if (!RowShown(g_vis[i])) return true;
    return false;
}
constexpr int kRowOrder[] = {kRowTeams, kRowFormat, kRowSeries, kRowRepick, kRowLosers, kRowMatch, kRowAssists, kRowFighters, kRowScreens, kRowCpu, kRowLives, kRowRatio, kRowTimer};   // top to bottom
static_assert(sizeof(kRowOrder) / sizeof(kRowOrder[0]) == kRows, "every row once");
void BuildVis() { g_shownRows = 0; for (int r : kRowOrder) if (RowShown(r)) g_vis[g_shownRows++] = r; }
int SlotOf(int r) { for (int i = 0; i < g_shownRows; i++) if (g_vis[i] == r) return i; return -1; }

void RowLook(uint8_t* o, int r) {
    int s = SlotOf(r);
    if (s < 0) return;
    if (r == g_row) reinterpret_cast<RowStateFn>(kRowState)(o, s, 1);
    else if (!RowEnabled(r)) reinterpret_cast<PlayFn>(kPlaySeq)(o, RowInst(s), kSeqRowDisable);
    else reinterpret_cast<RowStateFn>(kRowState)(o, s, 0);
}

void ShowRow(uint8_t* o, int r) {
    int slot = SlotOf(r);
    if (slot < 0) return;
    const Setting& s = kSettings[r];
    auto text = reinterpret_cast<SetTextFn>(kSetText);
    text(o, RowInst(slot), kTxtLabel, s.label);
    text(o, RowInst(slot), kTxtValue, s.values[g_val[r]]);
}

void FixValues(uint8_t* o) {
    for (int r = 0; r < kRows; r++) {      // top to bottom: a row only depends on the rows above it
        if (ValueAllowed(r, g_val[r])) continue;
        if (r == kRowTeams) { g_val[r] = kVsDefault; if (o) ShowRow(o, r); continue; }   // (Tournament in Training)
        for (int v = 0; v < kSettings[r].count; v++)
            if (ValueAllowed(r, v)) { g_val[r] = v; break; }
        if (o) ShowRow(o, r);
    }
}

void ShowHelp() {
    const Setting& s = kSettings[g_row];
    const char* h = s.help[g_val[g_row]] ? s.help[g_val[g_row]] : s.help[0];
    SetHelp(h ? h : "");
}

void OpenVs(uint8_t* o) {
    BuildVis();
    reinterpret_cast<ListBuildFn>(kListBuild)(o, g_shownRows, kMsgModeTitle, nullptr);   // kind = rows, frame
    reinterpret_cast<PlayRootFn>(kPlayRoot)(o, reinterpret_cast<const uint32_t*>(kKindOpenAnim)[g_shownRows]);
    SetTitle(o, g_training ? "Training Settings" : "Versus Settings");
    // No logo inside this small window. i_logo shows an external GUI resource (its object ids aren't in
    // option_2), so every id it could use is hidden; lookups of missing ids do nothing.
    for (uint32_t id = 0; id < 64; id++) reinterpret_cast<ShowObjFn>(kShowObj)(o, kElemLogo, id, 0);
    FixValues(nullptr);
    if (!RowEnabled(g_row) || SlotOf(g_row) < 0) g_row = 0;
    for (int i = 0; i < g_shownRows; i++) {
        ShowRow(o, g_vis[i]);
        RowLook(o, g_vis[i]);
    }
    ShowHelp();
}

void CloseVs(uint8_t* o) {      // back to Arcade / Versus / Training: the popup's own window and texts
    I32(o, 0x2E0) = kKindPopup;
    reinterpret_cast<PlayRootFn>(kPlayRoot)(o, reinterpret_cast<const uint32_t*>(kKindOpenAnim)[kKindPopup]);
    reinterpret_cast<TitleMsgFn>(kTitleMsg)(o, kMsgModeTitle);
    reinterpret_cast<ObjFn>(kModeShowItem)(o);   // item + help line
}

void LogVs(const char* what) {
    if (!g_log) return;
    char b[240];
    wsprintfA(b, "mode popup: %s (%s, %s, assists: %s, %s, %s%s%s%s)", what, kSettings[kRowTeams].values[g_val[kRowTeams]],
              kSettings[kRowMatch].values[SimulChosen() ? kMatchRowSimul : g_val[kRowMatch]], kSettings[kRowAssists].values[g_val[kRowAssists]],
              kSettings[kRowFighters].values[g_val[kRowFighters]], kSettings[kRowScreens].values[g_val[kRowScreens]],
              !RatioApplies() ? "" : g_val[kRowRatio] ? ", ratio: Auto" : ", ratio: Off",
              !TourneyChosen() ? "" : g_val[kRowSeries] ? (g_val[kRowFormat] ? ", tournament: Round Robin, one at a time" : g_val[kRowLosers] ? ", tournament: Knockout + losers bracket, one at a time" : ", tournament: Knockout, one at a time")
                  : g_val[kRowFormat] ? ", tournament: Round Robin" : g_val[kRowLosers] ? ", tournament: Knockout + losers bracket" : ", tournament: Knockout",
              g_val[kRowTimer] && !g_training ? ", infinite timer" : "");
    g_log(b);
}

// ---- Arcade Settings list ----
// Heroes can't be fewer than Players (each player has a hero of their own): with 3 players there is only 3 Heroes.
bool ArcAllowed(int r, int v) {
    if (r == kArcHeroes) return v >= g_arcVal[kArcPlayers];
    return true;
}
// After a Players change (or a load): a Heroes value no longer allowed goes up to the players' count.
void ArcFixValues() {
    if (!ArcAllowed(kArcHeroes, g_arcVal[kArcHeroes])) g_arcVal[kArcHeroes] = g_arcVal[kArcPlayers];
}
bool ArcEnabled(int r) {
    // Tag Team with teammates (more than one player means more than one hero too)
    if (r == kArcAssists) return g_arcVal[kArcMatch] == 0 && g_arcVal[kArcPlayers] > 0 && g_arcVal[kArcHeroes] > 0;
    if (r == kArcHeroes) return g_arcVal[kArcPlayers] < 2;                                // 3 players: always 3 heroes
    if (r == kArcPool) return g_arcVal[kArcStages] == 0;                                  // Random Stages
    if (r == kArcRatio) return g_arcVal[kArcHeroes] < 2;                                  // the CPU team always has 3
    return true;
}
static const wchar_t* const kArcKeys[kArcRows] = {L"players", L"heroes", L"match", L"assists", L"stages", L"pool", L"ratio"};
void ArcLoad() {
    if (g_arcLoaded) return;
    g_arcLoaded = true;
    const std::wstring& ini = input::IniPath();
    if (ini.empty()) return;
    for (int r = 0; r < kArcRows; r++) {
        int v = (int)GetPrivateProfileIntW(L"arcade", kArcKeys[r], kArcSettings[r].def, ini.c_str());
        g_arcVal[r] = v >= 0 && v < kArcSettings[r].count ? v : kArcSettings[r].def;
    }
    ArcFixValues();
}
void ArcSave() {
    const std::wstring& ini = input::IniPath();
    if (ini.empty()) return;
    const wchar_t* const* kKeys = kArcKeys;
    for (int r = 0; r < kArcRows; r++) {
        wchar_t b[8];
        swprintf_s(b, L"%d", g_arcVal[r]);
        WritePrivateProfileStringW(L"arcade", kKeys[r], b, ini.c_str());
    }
}
void ArcLook(uint8_t* o, int r) {
    if (r == g_arcRow) reinterpret_cast<RowStateFn>(kRowState)(o, r, 1);
    else if (!ArcEnabled(r)) reinterpret_cast<PlayFn>(kPlaySeq)(o, RowInst(r), kSeqRowDisable);
    else reinterpret_cast<RowStateFn>(kRowState)(o, r, 0);
}
void ArcShowRow(uint8_t* o, int r) {
    auto text = reinterpret_cast<SetTextFn>(kSetText);
    text(o, RowInst(r), kTxtLabel, kArcSettings[r].label);
    text(o, RowInst(r), kTxtValue, kArcSettings[r].values[g_arcVal[r]]);
}
void ArcHelp() {
    const Setting& s = kArcSettings[g_arcRow];
    const char* h = s.help[g_arcVal[g_arcRow]] ? s.help[g_arcVal[g_arcRow]] : s.help[0];
    // Players / Match texts follow Players + Heroes. Heroes past the players' count: in Tag Team the lead player runs
    // them; in Team Brawl a hero whose seat has no controller is the CPU's in the fight (party.cpp HeroInput: no pad ->
    // the game's CPU flag), the lead player picks it (TheSplitScreenGuy 2026-12-19).
    const int players = g_arcVal[kArcPlayers] + 1, heroes = g_arcVal[kArcHeroes] + 1, extra = heroes - players;
    const bool brawl = g_arcVal[kArcMatch] == 1;
    if (g_arcRow == kArcPlayers) {
        static const char* const kSolo[3] = {"One player, one hero.", "One player runs both heroes.",
                                             "One player runs the whole team of 3 heroes."};
        static const char* const kSoloBrawl[3] = {"One player, one hero.", "One player; in Team Brawl the CPU plays your 2nd hero.",
                                                  "One player; in Team Brawl the CPU plays your other 2 heroes."};
        if (players == 1) h = (brawl ? kSoloBrawl : kSolo)[heroes - 1];
        else if (players == 2) h = extra == 0 ? "Two players on one team, one hero each."
                                 : brawl ? "Two players on one team; in Team Brawl the CPU plays the 3rd hero."
                                         : "Two players on one team (player 1 also runs the third hero).";
    } else if (g_arcRow == kArcMatch && brawl) {
        h = extra == 2 ? "Everyone at once vs the CPU team; the CPU plays your 2 partners."
          : extra == 1 ? (heroes == 3 ? "Everyone at once vs the CPU team; the CPU plays your 3rd hero."
                                      : "Everyone at once vs the CPU team; the CPU plays your 2nd hero.")
          : heroes == 1 ? "Your hero against all 3 CPU heroes at once; Abyss one at a time." : h;
    } else if (g_arcRow == kArcMatch && heroes == 1) {
        h = "Classic arcade: your one hero against each CPU hero in turn.";
    }
    SetHelp(h ? h : "");
}
void OpenArc(uint8_t* o) {
    reinterpret_cast<ListBuildFn>(kListBuild)(o, kArcRows, kMsgModeTitle, nullptr);
    reinterpret_cast<PlayRootFn>(kPlayRoot)(o, reinterpret_cast<const uint32_t*>(kKindOpenAnim)[kArcRows]);
    SetTitle(o, "Arcade Settings");
    for (uint32_t id = 0; id < 64; id++) reinterpret_cast<ShowObjFn>(kShowObj)(o, kElemLogo, id, 0);
    if (g_arcRow < 0 || g_arcRow >= kArcRows || !ArcEnabled(g_arcRow)) g_arcRow = 0;
    for (int r = 0; r < kArcRows; r++) { ArcShowRow(o, r); ArcLook(o, r); }
    ArcHelp();
}
void LogArc(const char* what) {
    if (!g_log) return;
    char b[200];
    _snprintf_s(b, _TRUNCATE, "mode popup: %s (arcade: %s, %s, %s, assists: %s, %s, pool: %s%s)", what,
                kArcSettings[kArcPlayers].values[g_arcVal[kArcPlayers]], kArcSettings[kArcHeroes].values[g_arcVal[kArcHeroes]],
                kArcSettings[kArcMatch].values[g_arcVal[kArcMatch]],
                kArcSettings[kArcAssists].values[g_arcVal[kArcAssists]], kArcSettings[kArcStages].values[g_arcVal[kArcStages]],
                kArcSettings[kArcPool].values[g_arcVal[kArcPool]],
                !ArcEnabled(kArcRatio) ? "" : g_arcVal[kArcRatio] ? ", ratio: Auto" : ", ratio: Off");
    g_log(b);
}

bool g_decide = false;            // launch confirmed from the list: redirect the decide wait to our row

void ModeUpdateInner(uint8_t* o) {
    auto orig = reinterpret_cast<ObjFn>(kModeOrigUpdate);
    if (g_decide && o == g_vsObj && o[8] == 2 && o[9] == 0) {
        // State 2's first step plays DECIDE on the one-item selector (hidden in the list window) and
        // then waits for the animation of instance [obj+700]: play DECIDE on the chosen row instead
        // (FUN_14007B3A0 also points [obj+700] at it), so the wait ends and the launch goes on.
        g_decide = false;
        orig(o);
        reinterpret_cast<RowStateFn>(kRowState)(o, g_decideRow, 2);
        return;
    }
    if (o != g_vsObj || o[8] == 0) { g_vsObj = o; g_vsOpen = false; g_arcOpen = false; g_decide = false; assign::Forget(); }   // new popup
    if (o[8] == 0 && g_virt) {
        // Party Edition (TheSplitScreenGuy 2026-12-19): Versus, Arcade, Training - Arcade right after Versus. The popup is made anew
        // each time with the items Arcade (0), Versus (1), Training (2) at +0x340 (FUN_1400ADC90) and the cursor on the
        // first; the launch (state 2) and the item text both go by the type at the cursor, so reordering the list is
        // enough. The cursor then opens on Versus.
        int* items = reinterpret_cast<int*>(o + 0x340);
        const int n = I32(o, 0x33C);
        int ia = -1, iv = -1;
        for (int i = 0; i < n && i < 8; i++) { if (items[i] == kTypeArcade && ia < 0) ia = i; if (items[i] == kTypeVersus && iv < 0) iv = i; }
        if (ia >= 0 && iv > ia) {
            const int curType = I32(o, 0x338) >= 0 && I32(o, 0x338) < n ? items[I32(o, 0x338)] : -1;
            for (int i = ia; i < iv; i++) items[i] = items[i + 1];
            items[iv] = kTypeArcade;
            // a fresh popup's cursor (0, Arcade) stays on the first item, now Versus; any other keeps its mode
            if (!(curType == kTypeArcade && I32(o, 0x338) == 0))
                for (int i = 0; i < n && i < 8; i++) if (items[i] == curType) { I32(o, 0x338) = i; break; }
            reinterpret_cast<ObjFn>(kModeShowItem)(o);   // the init (vtable slot 5) already showed item 0's text
            if (g_log) g_log("mode popup: Party Edition order Versus / Arcade / Training");
        }
    }
    int cur = I32(o, 0x338), count = I32(o, 0x33C);

    if (g_arcOpen && assign::IsOpen()) {
        // Arcade: the Controllers screen (Team 1 only) on top of the Arcade Settings list.
        int r = assign::Update();
        if (r == 1) {                      // P1 pressed Start: the game launches Arcade (the popup's cursor is on it)
            o[8] = 2; o[9] = 0;
            g_arcOpen = false;
            g_decide = true;
            g_decideRow = g_arcRow;
            g_training = false;
            LeaveVersus();
            InterlockedExchange(&g_teamPlay, 0);
            InterlockedExchange(&g_boss, 0);
            ArcFixValues();
            InterlockedExchange(&g_arcHeroes, g_arcVal[kArcHeroes] + 1);
            InterlockedExchange(&g_teamSize[0], g_arcVal[kArcHeroes] + 1);   // (Team Brawl seats: ClashSeat / ClashFighters)
            InterlockedExchange(&g_teamSize[1], 3);
            InterlockedExchange(&g_arcade, 1);
            InterlockedExchange(&g_arcPlayers, g_arcVal[kArcPlayers] + 1);
            InterlockedExchange(&g_arcBrawl, g_arcVal[kArcMatch] == 1);
            InterlockedExchange(&g_arcStages, g_arcVal[kArcStages]);
            InterlockedExchange(&g_arcPool, g_arcVal[kArcPool]);
            InterlockedExchange(&g_ratio, ArcEnabled(kArcRatio) && g_arcVal[kArcRatio] == 1);
            InterlockedExchange(&g_arcBrawlLive, 0);
            // Assist calls: Each Player only means something in Tag Team with teammates (MatchType 1 = Player Assists)
            InterlockedExchange(&g_matchType, ArcEnabled(kArcAssists) && g_arcVal[kArcAssists] == 1 ? 1 : 0);
            InterlockedExchange(&g_cpuRandom, 0);
            InterlockedExchange(&g_lives, 1);
            InterlockedExchange(&g_fighters, 0);
            InterlockedExchange(&g_screens, 1);
            ArcSave();
            LogArc("Arcade launched");
            InterlockedIncrement(&g_launches);
        }
        return;                            // r == -1: back on the settings list
    }
    if (g_vsOpen && assign::IsOpen()) {
        // Controllers screen on top: the popup itself idles (its update would react to the same buttons).
        int r = assign::Update();
        if (r == 1) {                      // P1 pressed Start: the game launches Versus / Training
            o[8] = 2; o[9] = 0;
            g_vsOpen = false;
            g_decide = true;
            g_decideRow = SlotOf(g_row) < 0 ? 0 : SlotOf(g_row);
            InterlockedExchange(&g_arcade, 0);
            InterlockedExchange(&g_arcBrawlLive, 0);
            InterlockedExchange(&g_vsMode, TeamPlayChosen() || BossChosen() ? kVsHeroClash : TourneyChosen() ? kTeams3v3 : g_val[kRowTeams]);   // Team Play and Boss Clash run as a Hero Clash fight
            InterlockedExchange(&g_boss, BossChosen());
            InterlockedExchange(&g_teamSize[0], kVsModes[g_val[kRowTeams]].left);
            InterlockedExchange(&g_teamSize[1], kVsModes[g_val[kRowTeams]].right);
            InterlockedExchange(&g_teamPlay, TeamPlayChosen() ? kVsModes[g_val[kRowTeams]].left + kVsModes[g_val[kRowTeams]].right : 0);
            InterlockedExchange(&g_matchType, MatchTypeOf());
            InterlockedExchange(&g_infTimer, !g_training && g_val[kRowTimer] == 1);
            InterlockedExchange(&g_ratio, RatioApplies() && g_val[kRowRatio] == 1);
            InterlockedExchange(&g_tourney, TourneyChosen());
            InterlockedExchange(&g_losers, KnockoutChosen() && g_val[kRowLosers] == 1);
            InterlockedExchange(&g_repick, TourneyChosen() && g_val[kRowFormat] == 1 && g_val[kRowRepick] == 1);
            InterlockedExchange(&g_robin, TourneyChosen() && g_val[kRowFormat] == 1);
            InterlockedExchange(&g_oneByOne, TourneyChosen() && g_val[kRowSeries] == 1);
            InterlockedExchange(&g_screens, OneScreen() || TourneyChosen() ? 1 : g_val[kRowScreens] + 1);   // (row hidden on one screen)
            InterlockedExchange(&g_fighters, g_val[kRowFighters]);
            InterlockedExchange(&g_cpuRandom, !g_training && g_val[kRowCpu] == 1);
            InterlockedExchange(&g_lives, g_val[kRowTeams] == kVsHeroClash ? g_val[kRowLives] + 1 : 1);
            InterlockedExchange(&g_abyssTag, input::IniPath().empty() ||   // Abyss teams tag (TheSplitScreenGuy); tests: abyssTag=0 = chain
                                GetPrivateProfileIntW(L"debug", L"abyssTag", 1, input::IniPath().c_str()) != 0);
            LogVs(g_training ? "Training launched" : "Versus launched");
            InterlockedIncrement(&g_launches);
        }
        return;                            // r == -1: back on the settings list
    }
    if (assign::IsOpen()) assign::Close();   // popup closed or replaced underneath

    if (g_arcOpen) {
        if (o[8] != 1) { g_arcOpen = false; orig(o); return; }
        const int prevRow = g_arcRow;
        int row = g_arcRow;
        if (int dir = reinterpret_cast<SelectUDFn>(kSelectUD)(o, &row, 0, kArcRows - 1, 3, 0)) {
            for (int guard = 0; guard < kArcRows && !ArcEnabled(row); guard++)   // skip greyed rows (wrapping)
                row = (row + (dir > 0 ? 1 : -1) + kArcRows) % kArcRows;
            g_arcRow = row;
            ArcLook(o, prevRow);
            ArcLook(o, g_arcRow);
            ArcHelp();
        } else {
            const int n = kArcSettings[g_arcRow].count;
            if (int dir = reinterpret_cast<SelectFn>(kSelectLR)(o, &g_arcVal[g_arcRow], 0, n - 1, 3)) {
                for (int guard = 0; guard < n && !ArcAllowed(g_arcRow, g_arcVal[g_arcRow]); guard++)   // skip (wrapping)
                    g_arcVal[g_arcRow] = (g_arcVal[g_arcRow] + (dir > 0 ? 1 : -1) + n) % n;
                ArcFixValues();                                       // more players: at least that many heroes
                ArcShowRow(o, g_arcRow);
                ArcShowRow(o, kArcHeroes);
                for (int r = 0; r < kArcRows; r++) ArcLook(o, r);   // rows below grey out / back in
                ArcHelp();
            }
        }
        I32(o, 0x33C) = 1;                 // the game's own selector does nothing; confirm / back still work
        orig(o);
        I32(o, 0x33C) = count;
        I32(o, 0x338) = cur;               // stays on Arcade
        if (o[8] == 2) {                   // confirmed -> the Controllers screen (Team 1 only), launch on P1's Start
            o[8] = 1; o[9] = 0;
            assign::Open(g_arcVal[kArcPlayers] + 1, 0, false, false, false, false, true, g_arcVal[kArcMatch] == 1);
        } else if (o[8] == 4) {            // back -> Arcade / Versus / Training again
            o[8] = 1; o[9] = 0;
            g_arcOpen = false;
            assign::Forget();
            CloseVs(o);
            LogArc("back to mode list");
        }
        return;
    }

    if (g_vsOpen) {
        if (o[8] != 1) { g_vsOpen = false; orig(o); return; }
        int prevRow = g_row;
        int slot = SlotOf(g_row) < 0 ? 0 : SlotOf(g_row);
        if (int dir = reinterpret_cast<SelectUDFn>(kSelectUD)(o, &slot, 0, g_shownRows - 1, 3, 0)) {
            for (int guard = 0; guard < g_shownRows && !RowEnabled(g_vis[slot]); guard++)   // skip greyed rows (wrapping)
                slot = (slot + (dir > 0 ? 1 : -1) + g_shownRows) % g_shownRows;
            g_row = g_vis[slot];
            RowLook(o, prevRow);
            RowLook(o, g_row);
            ShowHelp();
        } else if (kSettings[g_row].count > 1) {
            int n = kSettings[g_row].count;
            auto valueAt = [&](int at) { return g_row == kRowTeams ? kVsOrder[at] : at; };
            int at = g_val[g_row];
            if (g_row == kRowTeams) for (int i = 0; i < n; i++) if (kVsOrder[i] == g_val[g_row]) { at = i; break; }
            if (int dir = reinterpret_cast<SelectFn>(kSelectLR)(o, &at, 0, n - 1, 3)) {
                for (int guard = 0; guard < n && !ValueAllowed(g_row, valueAt(at)); guard++)   // skip (wrapping)
                    at = (at + (dir > 0 ? 1 : -1) + n) % n;
                g_val[g_row] = valueAt(at);
                ShowRow(o, g_row);
                FixValues(o);                                         // e.g. 1 vs 1 drops Each Player
                RowLook(o, kRowMatch);                                // rows below grey out / back in
                RowLook(o, kRowAssists);
                RowLook(o, kRowFighters);
                RowLook(o, kRowScreens);
                RowLook(o, kRowCpu);
                if (VisChanged()) OpenVs(o);   // to / from Hero Clash: rows come / go
                ShowHelp();
            }
        }
        I32(o, 0x33C) = 1;                 // the game's own selector does nothing; confirm / back still work
        orig(o);
        I32(o, 0x33C) = count;
        I32(o, 0x338) = cur;               // stays on Versus
        if (o[8] == 2) {                   // confirmed -> the Controllers screen first (launch on P1's Start)
            o[8] = 1; o[9] = 0;
            const VsMode& vm = kVsModes[g_val[kRowTeams] >= 0 && g_val[kRowTeams] < kVsCount ? g_val[kRowTeams] : kVsDefault];
            // (TheSplitScreenGuy 2026-12-20: after a Team Play 2 vs 2, Hero Clash couldn't take more fighters: the last launch's Team Play
            // count (g_teamPlay, read by ClashFighters) stayed until the next launch, so the Controllers screen kept 4 seats.
            // The launch sets them again from the settings.)
            InterlockedExchange(&g_teamPlay, 0);
            InterlockedExchange(&g_arcBrawlLive, 0);
            InterlockedExchange(&g_boss, BossChosen());
            assign::Open(vm.left, vm.right, SimulChosen(), g_training, ClashChosen(), TeamPlayChosen(), false, false, BossChosen());
        } else if (o[8] == 4) {            // back -> Arcade / Versus / Training again
            o[8] = 1; o[9] = 0;
            g_vsOpen = false;
            assign::Forget();
            CloseVs(o);
            LogVs("back to mode list");
        }
        return;
    }

    int prev = o[8];
    orig(o);
    if (prev != 1 || o[8] != 2) return;    // not a confirm this frame
    int type = cur >= 0 && cur < count && cur < 8 ? I32(o, 0x340 + cur * 4) : -1;
    if (g_virt && (type == kTypeVersus || type == kTypeTraining)) {
        // Party Edition: Versus and Training open the settings list instead (the popup's cursor stays on
        // that item, so the launch afterwards is the chosen mode).
        o[8] = 1; o[9] = 0;
        g_vsOpen = true;
        g_training = type == kTypeTraining;
        for (int r = 0; r < kRows; r++)
            if (g_val[r] < 0 || g_val[r] >= kSettings[r].count) g_val[r] = kSettings[r].def;
        OpenVs(o);
        LogVs(g_training ? "Training settings" : "Versus settings");
    } else if (g_virt && type == kTypeArcade) {
        // Party Edition Arcade (TheSplitScreenGuy 2026-12-19): the Arcade Settings list, then the Controllers screen.
        o[8] = 1; o[9] = 0;
        g_arcOpen = true;
        ArcLoad();
        for (int r = 0; r < kArcRows; r++)
            if (g_arcVal[r] < 0 || g_arcVal[r] >= kArcSettings[r].count) g_arcVal[r] = kArcSettings[r].def;
        OpenArc(o);
        LogArc("Arcade settings");
    } else {
        LeaveVersus();
        InterlockedExchange(&g_arcade, 0);
        InterlockedExchange(&g_arcBrawlLive, 0);
    }
}

void ModeUpdate(uint8_t* o) {
    __try { ModeUpdateInner(o); }
    __except (EXCEPTION_EXECUTE_HANDLER) { g_vsOpen = false; g_arcOpen = false; assign::Close(); reinterpret_cast<ObjFn>(kModeOrigUpdate)(o); }
}

// ---- Versus Mode Results (the collection's screen after a Versus game) -----------------------------------
// UI class vtable 0x1408EE4E8 (slot 5 init FUN_1400B1220, slot 8 update FUN_1400B0C20), layout
// ui\1_menu\14_netWork\result. The corner labels are instance 0x39 / 0x3C, text element 3 (messages 0x98 /
// 0x99 = "Player 1" / "Player 2"). In a Party Edition Versus game they become "Team 1" / "Team 2", and the
// mod's menu overlay draws each team's player tags under them ("CPU" for a team nobody sat on).
constexpr uintptr_t kResVtable = 0x1408EE4E8, kResInit = 0x1400B1220, kResUpdate = 0x1400B0C20;
constexpr uint32_t kResLabelL = 0x39, kResLabelR = 0x3C, kResLabelText = 3;
DWORD g_resOpenedAt = 0;   // GetTickCount of the last init in a party game (0 = not a party results screen)

bool PartyVersusGame() { return g_choice == 1 && g_vsMode >= 0 && !g_training && !g_sessionVanilla; }

volatile DWORD g_resLastSeen = 0;   // GetTickCount of the last frame the offline Versus results screen ran

// Rematch row (TheSplitScreenGuy 2026-11-22): in a party Versus game it has three values - "Yes, same characters"
// (the next select enters the last picks by itself, vsel preset, and party.cpp covers it with a card),
// "Yes, change characters" (the game's Yes: back to the select) and "No". The row is the game's left / right
// value picker FUN_140079400(obj, obj+0x354, min 0, max 1, sound 3) in state 2 of the update (state byte
// obj+8); its max is the immediate of `MOV R9D,1` at 0x1400B0DD0 (raised to 2 here, 1 again for other
// screens). The text is instance 0xF element 8 (message 0x19 + value); on confirm state 3 goes to 4 (Yes)
// for value 0, else 5 (No): the choice is noted and the value mapped back to 0 / 1 for it.
constexpr uintptr_t kRematchMaxImm = 0x1400B0DD2;
int g_rematchPick = -1;            // 0 same characters, 1 change characters, 2 no (-1 = not chosen yet)
volatile long g_rematchSame = 0;   // the next select should replay the last picks
void SetRematchMax(uint32_t v) {
    auto* p = reinterpret_cast<uint32_t*>(kRematchMaxImm);
    if (*p == v || (*p != 1 && *p != 2)) return;
    DWORD old = 0;
    if (!VirtualProtect(p, 4, PAGE_EXECUTE_READWRITE, &old)) return;
    *p = v;
    VirtualProtect(p, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 4);
}
const char* const kRematchText[3] = {"Yes - same characters", "Yes - change characters", "No"};

// Hero Clash (user 2026-12-26): the "nP WINS" screen with the damage table stays until somebody presses a button; only then
// does the results window open over it. The window is held in the first step of its opening (state 0, step 0: nothing of
// it is on screen yet) by not running its update. A button that is still down from the fight doesn't count.
constexpr uintptr_t kMenuConfirm = 0x140078C70;   // (obj, sound): menu confirm of the controller in obj+0x2EC (3 = confirm sound)
constexpr DWORD kHoldMinMs = 700;
enum { kHoldAsk = 0, kHoldOn = 1, kHoldDone = 2 };
int g_resHold = kHoldDone;
DWORD g_resHoldAt = 0;
bool g_resHoldFree = false;   // every button was up since the hold began
bool HoldResults(uint8_t* o) {
    if (g_resHold == kHoldDone) return false;
    const DWORD now = GetTickCount();
    if (g_resHold == kHoldAsk) {
        if (!g_resOpenedAt || o[8] != 0 || o[9] != 0 || !selui::ClashTableShown()) { g_resHold = kHoldDone; return false; }
        g_resHold = kHoldOn; g_resHoldAt = now; g_resHoldFree = false;
        if (g_log) g_log("versus results: held, the damage table waits for a button");
    }
    bool menu = false;   // the collection's own confirm (also a keyboard without a seat), read every frame
    for (int i = 0; i < 5 && !menu; i++) {
        *reinterpret_cast<int*>(o + 0x2EC) = i;
        menu = reinterpret_cast<uint8_t (*)(uint8_t*, int)>(kMenuConfirm)(o, now - g_resHoldAt >= kHoldMinMs ? 3 : 0) != 0;
    }
    bool down = false;   // any player's face button or Start (seated or not)
    input::PadInfo pads[24];
    const int n = input::Pads(pads, 24);
    for (int i = 0; i < n; i++) if (pads[i].pad & (0xF000u | 0x0008u)) down = true;
    if (!down) g_resHoldFree = true;
    const bool pressed = now - g_resHoldAt >= kHoldMinMs && (menu || (down && g_resHoldFree));
    if (!pressed) {   // (MvC2 stands still from here on, its last picture with the table stays: the prompt is drawn over it, under the table)
        const float cx = 1433.f, y = 756.f, hw = 340.f;   // (canvas 1920 x 1080; the table's x 967 .. 1899, six rows end at 737)
        const uint32_t a = uint32_t(185.f + 70.f * sinf(float((now - g_resHoldAt) % 100000) * 0.005f));
        menuovl::Begin();
        menuovl::Rect(cx - hw, y, cx + hw, y + 56.f, 0xE0100828);
        menuovl::Frame(cx - hw, y, cx + hw, y + 56.f, 2, 0x80FFD040);
        menuovl::Text(cx, y + 14.f, "PRESS A BUTTON TO CONTINUE", 4, (a << 24) | 0xFFFFFF, 1);   // (the table's font)
        menuovl::End();
        return true;
    }
    if (g_log) {
        char b[96];
        _snprintf_s(b, _TRUNCATE, "versus results: opened after %lu ms (button)", now - g_resHoldAt);
        g_log(b);
    }
    g_resHold = kHoldDone;
    g_resOpenedAt = now;   // (the scoreboard's animation starts with the window)
    return false;
}

void ResInit(uint8_t* o) {
    g_resHold = kHoldAsk;
    __try { SetRematchMax(PartyVersusGame() ? 2 : 1); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    g_rematchPick = -1;
    reinterpret_cast<ObjFn>(kResInit)(o);
    g_resLastSeen = GetTickCount();
    g_resOpenedAt = 0;
    __try {
        if (!PartyVersusGame()) return;
        auto text = reinterpret_cast<SetTextFn>(kSetText);
        text(o, kResLabelL, kResLabelText, "Team 1");
        text(o, kResLabelR, kResLabelText, "Team 2");
        g_resOpenedAt = GetTickCount();
        if (g_log) g_log("versus results: labels set to Team 1 / Team 2");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Player tags of one side under its label (canvas 1920x1080; the labels sit at y ~246, the window's inner
// edges at x ~276 / ~1646). Players = the seats of the Controllers screen on that team.
void DrawResTags(int side, const bool* seated, int size) {
    const float y = 278, h = 40, gap = 10;
    float x = side == 0 ? 276.f : 1646.f;
    std::vector<int> pl;
    for (int k = 0; k < size; k++) if (seated[side + 2 * k]) pl.push_back(side + 2 * k);
    if (pl.empty()) {   // nobody on this team: the CPU played it
        float w = menuovl::FontWidth("CPU", 28) + 28;
        float x0 = side == 0 ? x : x - w;
        menuovl::Rect(x0, y, x0 + w, y + h, 0xC0303850);
        menuovl::FontText(x0 + w / 2, y + 6, "CPU", 28, 0xFFD8DEF0, 1);
        return;
    }
    if (side == 1) std::reverse(pl.begin(), pl.end());   // right side: 2P ends up next to the label's edge
    for (int p : pl) {
        char tag[8];
        _snprintf_s(tag, _TRUNCATE, "%dP", p + 1);
        float w = menuovl::FontWidth(tag, 30) + 26;
        float x0 = side == 0 ? x : x - w;
        uint32_t c = cursor::ColorArgbReal(p);
        menuovl::RectV(x0, y, x0 + w, y + h, (c & 0x00FFFFFF) | 0xF0000000, (c & 0x00FFFFFF) | 0xB0000000);
        menuovl::Frame(x0, y, x0 + w, y + h, 2, 0x80FFFFFF);
        menuovl::FontText(x0 + w / 2, y + 4, tag, 30, 0xFFFFFFFF, 1);
        x = side == 0 ? x0 + w + gap : x0 - gap;
    }
}

// ---- Win tally (future-work item 15): our own scoreboard over the middle of the results window ----------
// The collection counts 1P / 2P wins only (medal rows under LOSE / WIN); a party game has up to 6 players and
// CPU seats. party.cpp reports every match's winners (NoteMatchEnd); the tally lives until the next launch
// from the settings panel (a rematch keeps it).
struct Tally {
    long launch = -1;
    int games = 0, wins[6] = {}, ch[6] = {-1, -1, -1, -1, -1, -1};
    unsigned lastWin = 0, inMask = 0;
    unsigned humanMask = 0;   // seats with a controller at the end of the last game (the rest are CPU)
} g_tally;
unsigned HumanSeats() {
    unsigned m = 0;
    input::PadInfo pads[24];
    const int n = input::Pads(pads, 24);
    for (int i = 0; i < n; i++) if (pads[i].player >= 0 && pads[i].player < 6) m |= 1u << pads[i].player;
    return m;
}
bool TallyMatchI() { return PartyVersusGame() && g_matchType != kMatchSimultaneous; }
void NoteMatchEndI(unsigned winMask, unsigned inMask, const int ch[6]) {
    if (g_tally.launch != g_launches) g_tally = Tally(), g_tally.launch = g_launches;
    // Any number of players and CPU seats (TheSplitScreenGuy 2026-12-10): a seat that joined, left, or went from player to CPU
    // (or back) since the last game starts again from 0 wins; the rest keep counting.
    const unsigned human = HumanSeats() & inMask;
    if (g_tally.games > 0)
        for (int i = 0; i < 6; i++) {
            const unsigned b = 1u << i;
            if ((g_tally.inMask & b) != (inMask & b) || (g_tally.humanMask & b) != (human & b)) g_tally.wins[i] = 0;
        }
    g_tally.games++;
    g_tally.lastWin = winMask;
    g_tally.inMask = inMask;
    g_tally.humanMask = human;
    for (int i = 0; i < 6; i++) {
        if (winMask & (1u << i)) g_tally.wins[i]++;
        g_tally.ch[i] = ch[i];
    }
    if (g_log) {
        char b[160];
        _snprintf_s(b, _TRUNCATE, "tally: game %d, winners %02X (in %02X), wins %d %d %d %d %d %d", g_tally.games, winMask, inMask,
                    g_tally.wins[0], g_tally.wins[1], g_tally.wins[2], g_tally.wins[3], g_tally.wins[4], g_tally.wins[5]);
        g_log(b);
    }
}
std::string TitleCase(const char* n) {
    std::string s = n ? n : "";
    bool start = true;
    for (char& c : s) {
        if (isalpha((unsigned char)c)) { c = start ? (char)toupper((unsigned char)c) : (char)tolower((unsigned char)c); start = false; }
        else start = c == ' ' || c == '-' || c == '.';
    }
    return s;
}
// One card: player colour, tag, character, the session's wins (big), a gold frame + "WINNER" for this game's winner.
void DrawTallyCard(int seat, float x0, float y0, float x1, float y1, bool human, bool won, bool leader, float t) {
    // (CPU cards too take their seat's Party Edition player colour - TheSplitScreenGuy 2026-12-10; the tag says CPU)
    uint32_t c = cursor::ColorArgbReal(seat) & 0x00FFFFFF;
    auto dim = [](uint32_t c, int pct) {
        uint32_t r = ((c >> 16) & 0xFF) * pct / 100, g = ((c >> 8) & 0xFF) * pct / 100, b = (c & 0xFF) * pct / 100;
        return (r << 16) | (g << 8) | b;
    };
    const float w = x1 - x0, cx = (x0 + x1) / 2;
    menuovl::Rect(x0 + 6, y0 + 8, x1 + 6, y1 + 8, 0x70000000);   // drop shadow
    menuovl::RectV(x0, y0, x1, y1, 0xFF000000 | dim(c, 80), 0xFF000000 | dim(c, 26));
    menuovl::RectV(x0, y0, x1, y0 + (y1 - y0) * 0.45f, 0x30FFFFFF, 0x00FFFFFF);   // gloss
    // slanted stripes
    for (float sx = x0 - (y1 - y0); sx < x1; sx += 34) {
        float q[8] = {sx, y1, sx + 12, y1, sx + 12 + (y1 - y0) * 0.5f, y0, sx + (y1 - y0) * 0.5f, y0};
        for (int k = 0; k < 8; k += 2) q[k] = q[k] < x0 ? x0 : q[k] > x1 ? x1 : q[k];
        menuovl::Quad(q, 0x0CFFFFFF);
    }
    // The seat's winner portrait behind the win count (future-work item 36, TheSplitScreenGuy 2026-12-10), faded out towards
    // the bottom so the number stays readable. (Slot = seat, set when the match ended; empty = nothing drawn.)
    {
        const float top = y0 + 100, side = (std::min)(w, y1 - top);   // (under the tag bar and the name)
        const float ix0 = cx - side / 2, ix1 = cx + side / 2;
        menuovl::Image(seat, ix0, top, ix1, top + side, 0xC8FFFFFF, 0.f, 1.f, 1.f, 0.f);   // rows bottom-up
        menuovl::RectV(x0, top + side * 0.35f, x1, y1, 0x00000000, 0xB0000000);
    }
    if (won) {
        float glow = 0.5f + 0.5f * sinf(t * 5.f);
        uint32_t a = uint32_t(0x60 + 0x9F * glow) << 24;
        menuovl::Frame(x0 - 7, y0 - 7, x1 + 7, y1 + 7, 4, a | 0xFFD040);
        menuovl::Frame(x0 - 2, y0 - 2, x1 + 2, y1 + 2, 4, 0xFFFFD040);
    } else
        menuovl::Frame(x0, y0, x1, y1, 2, human ? 0x90FFFFFF : 0x60FFFFFF);
    char tag[8];
    if (human) _snprintf_s(tag, _TRUNCATE, "%dP", seat + 1);
    else strcpy_s(tag, "CPU");
    menuovl::RectV(x0, y0, x1, y0 + 52, 0xFF000000 | c, 0xFF000000 | dim(c, 60));
    menuovl::FontText(cx, y0 + 6, tag, 40, 0xFFFFFFFF, 1);
    std::string name = g_tally.ch[seat] >= 0 ? TitleCase(sprdata::CharName(g_tally.ch[seat])) : "";
    float ns = 30;
    while (ns > 16 && menuovl::FontWidth(name.c_str(), ns) > w - 16) ns -= 2;
    menuovl::FontText(cx, y0 + 66, name.c_str(), ns, 0xFFE8ECF8, 1);
    char num[8];
    _snprintf_s(num, _TRUNCATE, "%d", g_tally.wins[seat]);
    float big = 150 + (won ? 22.f * expf(-t * 2.5f) * (1.f + sinf(t * 18.f)) * 0.5f : 0.f);
    uint32_t nc = leader ? 0xFFFFD84A : 0xFFFFFFFF;
    float ny = (y0 + y1) / 2 - big / 2 + 18;
    menuovl::FontText(cx, ny, num, big, nc, 1);
    menuovl::FontText(cx, ny + big - 6, g_tally.wins[seat] == 1 ? "WIN" : "WINS", 28, 0xFFC8CEE0, 1);
    if (won) {   // ribbon + crown over the top edge
        const float rw = (std::min)(w - 20.f, 170.f), ry = y1 - 54;
        menuovl::RectV(cx - rw / 2, ry, cx + rw / 2, ry + 40, 0xFFFFE070, 0xFFE0A020);
        menuovl::Frame(cx - rw / 2, ry, cx + rw / 2, ry + 40, 2, 0xFF7A4A00);
        menuovl::FontText(cx, ry + 4, "WINNER", 30, 0xFF402000, 1, false);
        const float cy = y0 - 30, cw = 26;
        float base[8] = {cx - cw, cy + 22, cx + cw, cy + 22, cx + cw, cy + 30, cx - cw, cy + 30};
        menuovl::Quad(base, 0xFFFFD040);
        menuovl::Tri(cx - cw, cy + 22, cx - cw, cy, cx - cw / 2, cy + 22, 0xFFFFD040);
        menuovl::Tri(cx - cw / 2, cy + 22, cx, cy - 6, cx + cw / 2, cy + 22, 0xFFFFD040);
        menuovl::Tri(cx + cw / 2, cy + 22, cx + cw, cy, cx + cw, cy + 22, 0xFFFFD040);
    }
}
// The scoreboard: covers the window's middle (canvas 1920x1080: inside x ~268..1652, between the title bar and
// the Rematch row, y ~232..826).
void DrawTally(const bool* seated) {
    const float X0 = 268, X1 = 1652, Y0 = 232, Y1 = 826;
    const float t = (GetTickCount() - g_resOpenedAt - 450) / 1000.f;
    menuovl::RectV(X0, Y0, X1, Y1, 0xFF14183A, 0xFF0A0C1E);
    menuovl::RectH(X0, Y0, X1, Y0 + 3, 0x00FFD040, 0xC0FFD040);
    menuovl::Frame(X0, Y0, X1, Y1, 2, 0x50FFFFFF);
    const bool boss = BossClash(), clash = g_vsMode == kVsHeroClash && !g_teamPlay && !boss;
    // headline: this game's result
    char head[32] = "DRAW";
    uint32_t hc = 0xFFE0E4F0;
    unsigned wm = g_tally.lastWin;
    if (wm) {
        int first = 0;
        while (!(wm & (1u << first))) first++;
        if (clash) {
            if (seated[first]) _snprintf_s(head, _TRUNCATE, "%dP WINS!", first + 1);
            else strcpy_s(head, "CPU WINS!");
            hc = cursor::ColorArgbReal(first) | 0xFF000000;
        } else if (boss) {
            strcpy_s(head, (wm >> kBossRec) & 1 ? "THE BOSS WINS!" : "THE BOSS IS DOWN!");
            hc = 0xFFFFD84A;
        } else {
            bool anyHuman = false;
            for (int i = 0; i < 6; i++) if ((wm & (1u << i)) && seated[i]) anyHuman = true;
            _snprintf_s(head, _TRUNCATE, anyHuman ? "TEAM %d WINS!" : "CPU TEAM %d WINS!", (first & 1) + 1);
            hc = 0xFFFFD84A;
        }
    }
    float slide = t < 0.35f ? (1.f - t / 0.35f) : 0.f;
    menuovl::FontText(960 - slide * 600, Y0 + 18, head, 78, hc, 1);
    char sub[48];
    _snprintf_s(sub, _TRUNCATE, "Wins this session  -  game %d", g_tally.games);
    menuovl::FontText(960, Y0 + 108, sub, 28, 0xFFA8B0CC, 1);
    // cards
    int order[6], n = 0;
    int most = 0;
    for (int i = 0; i < 6; i++) if (g_tally.inMask & (1u << i)) most = (std::max)(most, g_tally.wins[i]);
    if (boss) { for (int i : {0, 2, 3, 4, 5, kBossRec}) if (g_tally.inMask & (1u << i)) order[n++] = i; }   // the challengers, "VS", the boss
    else if (clash) { for (int i = 0; i < 6; i++) if (g_tally.inMask & (1u << i)) order[n++] = i; }
    else {
        for (int i = 0; i < 6; i += 2) if (g_tally.inMask & (1u << i)) order[n++] = i;
        for (int i = 1; i < 6; i += 2) if (g_tally.inMask & (1u << i)) order[n++] = i;
    }
    if (!n) return;
    int left = 0;
    for (int k = 0; k < n; k++) if (boss ? order[k] != kBossRec : !(order[k] & 1)) left++;
    const float gap = 22, vs = clash ? 0.f : 110.f;
    float cw = (X1 - X0 - 60 - vs - gap * (n - 1)) / n;
    if (cw > 230) cw = 230;
    const float total = cw * n + gap * (n - 1) + vs;
    float x = 960 - total / 2;
    const float cy0 = Y0 + 190, cy1 = Y1 - 40;
    for (int k = 0; k < n; k++) {
        if (!clash && k == left && left > 0) {   // "VS" between the teams
            menuovl::FontText(x + vs / 2 - gap / 2, (cy0 + cy1) / 2 - 36, "VS", 64, 0xFFFFFFFF, 1);
            x += vs;
        }
        const int seat = order[k];
        float drop = t < 0.6f ? (1.f - t / 0.6f) * (1.f - t / 0.6f) * 300.f * (1.f + k * 0.25f) : 0.f;
        DrawTallyCard(seat, x, cy0 + drop, x + cw, cy1 + drop, seated[seat], (wm >> seat) & 1, most > 0 && g_tally.wins[seat] == most, t);
        x += cw + gap;
    }
}
void ResUpdate(uint8_t* o) {
    uint8_t before = o[8];
    __try {
        if (HoldResults(o)) { g_resLastSeen = GetTickCount(); return; }
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_resHold = kHoldDone; }
    reinterpret_cast<ObjFn>(kResUpdate)(o);
    g_resLastSeen = GetTickCount();
    __try {
        if (g_resOpenedAt && *reinterpret_cast<uint32_t*>(kRematchMaxImm) == 2) {
            int* val = reinterpret_cast<int*>(o + 0x354);
            if (o[8] == 2 && *val >= 0 && *val <= 2)
                reinterpret_cast<SetTextFn>(kSetText)(o, 0xF, 8, kRematchText[*val]);
            if (before == 2 && o[8] == 3 && g_rematchPick < 0) {   // confirmed
                g_rematchPick = *val;
                InterlockedExchange(&g_rematchSame, g_rematchPick == 0 ? 1 : 0);
                *val = g_rematchPick == 2 ? 1 : 0;   // the game's own Yes / No from here
                if (g_log) g_log(g_rematchPick == 0 ? "versus results: rematch, same characters"
                                 : g_rematchPick == 1 ? "versus results: rematch, change characters" : "versus results: no rematch");
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    __try {
        // Wait for the window's open animation before drawing on top of it.
        const bool champion = Tournament() && tourney::Champion(nullptr) >= 0;
        const DWORD opening = champion ? 100 : 450;   // (e180o: a tournament covers the whole window, before the game's WIN / LOSE fades in)
        if (!g_resOpenedAt || GetTickCount() - g_resOpenedAt < opening) return;
        bool seated[6] = {};   // player or CPU as it was when the game ended (controllers may come and go since)
        const bool tally = TallyMatchI() && g_tally.launch == g_launches && g_tally.games > 0;
        const unsigned hm = tally ? g_tally.humanMask : HumanSeats();
        for (int i = 0; i < 6; i++) seated[i] = (hm >> i) & 1;
        menuovl::Begin();
        if (champion) tourney::DrawResults(268, 232, 1652, 826, (GetTickCount() - g_resOpenedAt - opening) / 1000.f);
        else if (tally) DrawTally(seated);
        else for (int side = 0; side < 2; side++) DrawResTags(side, seated, VersusSize(g_vsMode, side));
        menuovl::End();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool InstallVersusResults() {
    auto* vt = reinterpret_cast<uintptr_t*>(kResVtable);
    if (vt[5] != kResInit || vt[8] != kResUpdate) return false;
    DWORD old = 0;
    if (!VirtualProtect(vt, 16 * sizeof(uintptr_t), PAGE_READWRITE, &old)) return false;
    InterlockedExchangePointer(reinterpret_cast<PVOID*>(&vt[5]), reinterpret_cast<PVOID>(&ResInit));
    InterlockedExchangePointer(reinterpret_cast<PVOID*>(&vt[8]), reinterpret_cast<PVOID>(&ResUpdate));
    VirtualProtect(vt, 16 * sizeof(uintptr_t), old, &old);
    return true;
}

// ---- Pause menu (the collection's in-game menu: Resume ... Change Character ... Quit) ----------------------
// vtable 0x1408EB750, slot 8 update FUN_1400A1370 (state byte obj+8; state 2 = input FUN_1400A2160, rows
// redrawn by FUN_1400A3700). Row types obj+0x344 + i*4 (count obj+0x33C, cursor obj+0x338), built by
// FUN_1400A0B00. **Type 8 = "Change Character" with a stage value**: left / right pick [0x140ACD3A0]+0x848
// (the stage index the select's FUN_14062CB70 uses; max obj+0x3AC) and FUN_1400A3700 draws the arrow row
// look plus "Stage: ..." in text object 0xB. **Type 9** runs the same action (state 5 -> 0xE: MvC2 reboots
// into its select), same help message 0x279, but has no value. Party Edition Versus / Training sessions
// have their own stage selector (TheSplitScreenGuy 2026-11-24: drop the pause menu's stage choice), so every type 8 row
// is turned into type 9 before the original update runs; vanilla / Arcade keep it.
constexpr uintptr_t kPauseVtable = 0x1408EB750, kPauseUpdate = 0x1400A1370;
constexpr uintptr_t kStageApp = 0x140ACD3A0;   // the app block whose +0x848 is the pause menu's stage

bool PartyStageSelector() { return g_choice == 1 && g_vsMode >= 0 && !g_sessionVanilla; }

// The paused game is MvC2 (the pause menu belongs to the whole collection).
bool PauseIsMvc2() {
    __try {
        const uint8_t* m = *reinterpret_cast<uint8_t**>(game::kMachinePtr);
        return m && *reinterpret_cast<const int*>(m + game::kMachGameId) == game::kGameIdMvc2;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
DWORD g_pauseSeen = 0;   // last frame the pause menu updated (PauseMenuOpen)
int g_pauseState = 0;    // its state byte: 0 closed (it updates anyway), 1 opening, 2 input, 4 closing
void PauseUpdate(uint8_t* o) {
    g_pauseSeen = GetTickCount();
    g_pauseState = o[8];
    {
        static int last = -1;
        if (o[8] != last && g_log) {
            last = o[8];
            char b[64];
            _snprintf_s(b, sizeof(b), _TRUNCATE, "pause menu: state %d", last);
            g_log(b);
        }
    }
    __try {
        if (PartyStageSelector() && PauseIsMvc2()) {
            int n = *reinterpret_cast<int*>(o + 0x33C);
            if (n > 0 && n <= 10)
                for (int i = 0; i < n; i++) {
                    int& type = *reinterpret_cast<int*>(o + 0x344 + i * 4);
                    if (type == 8) type = 9;
                }
            uint8_t* app = *reinterpret_cast<uint8_t**>(kStageApp);
            if (app) *reinterpret_cast<int*>(app + 0x848) = 0;   // no pause-menu stage left over (selector forces its own)
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    // Buttons page (item 19): Select on any seated controller while the menu takes input (state 2) opens that
    // pad's own layout; the menu doesn't update meanwhile (so its cursor ignores P1 / P2 there).
    // (2026-12-24: only in a Party Edition session - this menu is every game's, online too)
    const bool party = g_choice == 1 && !g_sessionVanilla && PauseIsMvc2();
    if (party && (assign::ButtonsOpen() || (o[8] == 2 && assign::PauseButtonsWatch()))) {
        assign::ButtonsUpdate();
        if (assign::ButtonsOpen() || assign::PauseButtonsWatch()) return;
    }
    reinterpret_cast<ObjFn>(kPauseUpdate)(o);
}

bool InstallPauseMenu() {
    auto* vt = reinterpret_cast<uintptr_t*>(kPauseVtable);
    if (vt[8] != kPauseUpdate) return false;
    DWORD old = 0;
    if (!VirtualProtect(&vt[8], sizeof(uintptr_t), PAGE_READWRITE, &old)) return false;
    InterlockedExchangePointer(reinterpret_cast<PVOID*>(&vt[8]), reinterpret_cast<PVOID>(&PauseUpdate));
    VirtualProtect(&vt[8], sizeof(uintptr_t), old, &old);
    return true;
}

bool InstallModePopup() {
    auto* vt = reinterpret_cast<uintptr_t*>(kModeVtable);
    if (vt[8] != kModeOrigUpdate) return false;
    DWORD old = 0;
    if (!VirtualProtect(&vt[8], sizeof(uintptr_t), PAGE_READWRITE, &old)) return false;
    InterlockedExchangePointer(reinterpret_cast<PVOID*>(&vt[8]), reinterpret_cast<PVOID>(&ModeUpdate));
    VirtualProtect(&vt[8], sizeof(uintptr_t), old, &old);
    return true;
}

}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }

int VersusMode() { return g_vsMode; }
bool TrainingLaunch() { return g_training; }
int MatchType() { return g_matchType; }
int Screens() { return g_screens; }
int Fighters() { return g_fighters; }
bool CpuRandom() { return g_cpuRandom != 0; }
bool AbyssTagTeam() { return g_abyssTag != 0; }
long Launches() { return g_launches; }
int VersusModeCount() { return kVsCount; }
int g_clashFighters = 6;
// (Arcade Team Brawl, TheSplitScreenGuy 2026-12-19: while its fight is on it is a Team Play fight, the team's 1-3 heroes vs the
// CPU's 3: g_teamSize = {Heroes, 3}, set at the launch, as a Versus Team Play 1 vs 3 / 2 vs 3)
// Boss Clash (2026-12-30): a Hero Clash of six with two sides, the boss (record 1 = 2P, the right seat of the Controllers screen)
// and the five others. SameSide: the two records never fight each other (Hero Clash: only i == j; Team Play: the teams).
bool BossClash() { return g_boss != 0 && g_vsMode == kVsHeroClash && g_teamPlay == 0 && g_arcade == 0; }
float BossSize() { return BossClash() ? g_bossSet[0] / 100.f : 1.f; }
int BossDamage() { return BossClash() ? (int)g_bossSet[1] : 100; }
int BossMeter() { return BossClash() ? (int)g_bossSet[2] : 100; }
int BossHealth() { return BossClash() ? (std::max)(10, (int)g_bossSet[8]) : 100; }
int BossBlocking() { return BossClash() ? (int)g_bossSet[3] : 2; }
int BossArmorBack() { return 60 * (std::max)(1, (int)g_bossSet[7]); }
int BossArmorDmg() { return BossClash() && g_bossSet[5] == 1 ? (std::max)(1, (int)g_bossSet[6]) : 0; }
int BossArmor() { return BossClash() ? (std::max)(1, (int)g_bossSet[4]) : 1; }
bool InfiniteTimer() { return g_infTimer != 0 && g_vsMode >= 0 && g_arcade == 0 && VersusMode() >= 0 && !TrainingLaunch(); }
// The boss's settings (BossSet rows). The values as the screen shows them.
struct BossRow { const char* label; const char* v[6]; int pct[6]; int n; const char* help[6]; };
const BossRow kBossRows[kBossSetN] = {
    {"SIZE", {"NORMAL", "1.25X", "1.5X", "1.75X", "2X", "3X"}, {100, 125, 150, 175, 200, 300}, 6,
     {"AS BIG AS EVERYONE ELSE", "A BIT BIGGER, ATTACKS AND ALL", "HALF AS BIG AGAIN, ATTACKS AND ALL", "MUCH BIGGER, ATTACKS AND ALL",
      "TWICE AS BIG. WORKS BEST FOR TALL CHARACTERS", "THREE TIMES AS BIG. BEST FOR SMALL ONES, LIKE SERVBOT"}},
    {"DAMAGE", {"NORMAL", "1.25X", "1.5X", "2X", "3X"}, {100, 125, 150, 200, 300}, 5,
     {"HITS AS HARD AS EVERYONE ELSE", "HITS A QUARTER HARDER", "HITS HALF AS HARD AGAIN", "HITS TWICE AS HARD", "HITS THREE TIMES AS HARD"}},
    {"METER GAIN", {"NORMAL", "1.5X", "2X", "3X", "5X"}, {100, 150, 200, 300, 500}, 5,
     {"GAINS HYPER METER LIKE EVERYONE ELSE", "GAINS HYPER METER HALF AS FAST AGAIN", "GAINS HYPER METER TWICE AS FAST",
      "GAINS HYPER METER THREE TIMES AS FAST", "GAINS HYPER METER FIVE TIMES AS FAST"}},
    {"BLOCKING", {"NEVER", "WHEN BROKEN", "ALWAYS"}, {0, 1, 2}, 3,
     {"THE BOSS CAN'T BLOCK", "THE BOSS ONLY BLOCKS WHILE ITS ARMOR IS BROKEN", "THE BOSS CAN BLOCK. BLOCKED HYPERS STILL COUNT AGAINST ITS ARMOR"}},
    {"HYPERS TO BREAK IT", {"1", "2", "3", "4", "5"}, {1, 2, 3, 4, 5}, 5,
     {"ONE HYPER COMBO BREAKS THE ARMOR", "TWO HYPER COMBOS BREAK THE ARMOR", "THREE HYPER COMBOS BREAK THE ARMOR", "FOUR HYPER COMBOS BREAK THE ARMOR", "FIVE HYPER COMBOS BREAK THE ARMOR"}},
    {"ARMOR BREAKS BY", {"HYPERS", "DAMAGE"}, {0, 1}, 2, {"ONLY HYPER COMBOS BREAK THE ARMOR", "EVERY HIT WEARS THE ARMOR DOWN, HYPERS THE MOST"}},
    {"DAMAGE TO BREAK IT", {"5%", "10%", "15%", "20%"}, {5, 10, 15, 20}, 4,
     {"BREAKS ONCE THE BOSS LOST 5% OF ITS HEALTH", "BREAKS ONCE THE BOSS LOST 10% OF ITS HEALTH", "BREAKS ONCE THE BOSS LOST 15% OF ITS HEALTH", "BREAKS ONCE THE BOSS LOST 20% OF ITS HEALTH"}},
    {"ARMOR RETURNS", {"3 SECONDS", "5 SECONDS", "7 SECONDS", "10 SECONDS", "15 SECONDS"}, {3, 5, 7, 10, 15}, 5,
     {"THE ARMOR IS BACK AFTER 3 SECONDS. HARD", "THE ARMOR IS BACK AFTER 5 SECONDS", "THE ARMOR IS BACK AFTER 7 SECONDS", "THE ARMOR IS BACK AFTER 10 SECONDS", "THE ARMOR IS BACK AFTER 15 SECONDS. EASY"}},
    {"HEALTH", {"NORMAL", "1.5X", "3X", "4.5X", "6X", "9X"}, {100, 150, 300, 450, 600, 900}, 6,   // (against one challenger's: TheSplitScreenGuy 2026-12-30)
     {"AS MUCH HEALTH AS A CHALLENGER", "HALF AS MUCH AGAIN AS A CHALLENGER. FOR SMALL FIGHTS", "THREE TIMES A CHALLENGER'S HEALTH", "FOUR AND A HALF TIMES A CHALLENGER'S HEALTH", "SIX TIMES A CHALLENGER'S HEALTH", "NINE TIMES A CHALLENGER'S HEALTH. A LONG FIGHT"}}};
int BossSetIndex(int r) {   // the nearest value the row has
    int best = 0;
    for (int i = 1; i < kBossRows[r].n; i++) if (abs(kBossRows[r].pct[i] - (int)g_bossSet[r]) < abs(kBossRows[r].pct[best] - (int)g_bossSet[r])) best = i;
    return best;
}
const char* BossSetLabel(int r) { return kBossRows[r].label; }
const char* BossSetValue(int r, int pct) {
    for (int i = 0; i < kBossRows[r].n; i++) if (kBossRows[r].pct[i] == pct) return kBossRows[r].v[i];
    static char b[2][12]; static int k = 0; k ^= 1;
    _snprintf_s(b[k], _TRUNCATE, "%d%%", pct);   // (a preset edited by hand)
    return b[k];
}
const char* BossSetHelp(int r) { return kBossRows[r].help[BossSetIndex(r)]; }
int BossSet(int r) { return (int)g_bossSet[r]; }
void SetBossSet(int r, int pct) { if (r >= 0 && r < kBossSetN) InterlockedExchange(&g_bossSet[r], pct); }
void StepBossSet(int r, int d) { const int n = kBossRows[r].n; SetBossSet(r, kBossRows[r].pct[(BossSetIndex(r) + d + n) % n]); }
static const wchar_t* const kBossIni[kBossSetN] = {L"bossSize", L"bossDamage", L"bossMeter", L"bossBlocking", L"bossArmor", L"bossBreakBy", L"bossBreakDamage", L"bossArmorBack", L"bossHealth"};
void LoadBossSet(const wchar_t* ini) {
    for (int r = 0; r < kBossSetN; r++) {
        SetBossSet(r, (int)GetPrivateProfileIntW(L"clash", kBossIni[r], (int)g_bossSet[r], ini));
        SetBossSet(r, kBossRows[r].pct[BossSetIndex(r)]);
    }
}
void SaveBossSet() {
    if (input::IniPath().empty()) return;
    for (int r = 0; r < kBossSetN; r++) { wchar_t b[12]; wsprintfW(b, L"%d", BossSet(r)); WritePrivateProfileStringW(L"clash", kBossIni[r], b, input::IniPath().c_str()); }
}
int BossChallengers() { return (int)g_bossSeats; }
void SetBossChallengers(int n) { InterlockedExchange(&g_bossSeats, n < 1 ? 1 : n > 5 ? 5 : n); }
bool SameSide(int i, int j) { return i == j || (BossClash() ? (i == kBossRec) == (j == kBossRec) : TeamPlay() && ((i ^ j) & 1) == 0); }
int ClashFighters() { return g_boss && !g_arcBrawlLive && !g_teamPlay ? (int)g_bossSeats + 1 : g_arcBrawlLive ? int(g_teamSize[0] + g_teamSize[1]) : g_teamPlay ? (int)g_teamPlay : g_clashFighters; }
bool TeamPlay() { return (g_teamPlay != 0 && g_vsMode == kVsHeroClash) || g_arcBrawlLive != 0; }
bool ArcadeLaunch() { return g_arcade != 0 && g_choice == 1 && !g_sessionVanilla; }
int ArcadePlayers() { return (int)g_arcPlayers; }
bool ArcadeBrawl() { return ArcadeLaunch() && g_arcBrawl != 0; }
bool ArcadeRandomStages() { return ArcadeLaunch() && g_arcStages == 0; }
int ArcadeStagePool() { return (int)g_arcPool; }
void SetArcadeBrawlLive(bool on) { InterlockedExchange(&g_arcBrawlLive, on && ArcadeBrawl() ? 1 : 0); }
bool ArcadeBrawlLive() { return g_arcBrawlLive != 0; }
// Record rec has a fighter in this Hero Clash fight: records 0..n-1, or in Team Play (uneven teams leave gaps,
// e.g. 1 vs 2 = records 0, 1, 3) the first g_teamSize[side] slots of each side.
bool ClashSeat(int rec) {
    if (rec < 0 || rec >= 6) return false;
    if (TeamPlay()) return (rec >> 1) < g_teamSize[rec & 1];
    return rec < ClashFighters();
}
bool TallyMatch() { return TallyMatchI(); }
void NoteMatchEnd(unsigned winMask, unsigned inMask, const int ch[6]) { NoteMatchEndI(winMask, inMask, ch); }
volatile LONG g_teamArrows = 1;   // [clash] teamArrows: Team Play arrows over the fighters (editor Game settings)
bool TeamArrows() { return g_teamArrows != 0; }
void SetTeamArrows(bool on) { InterlockedExchange(&g_teamArrows, on ? 1 : 0); }
volatile LONG g_armorFx = 1;   // [clash] bossArmorFx: the super armor on the boss's sprite (TheSplitScreenGuy 2026-12-30: off for clean clips)
bool ArmorFx() { return g_armorFx != 0; }
void SetArmorFx(bool on) { InterlockedExchange(&g_armorFx, on ? 1 : 0); }
// [clash] team1Color / team2Color = rrggbb (TheSplitScreenGuy 2026-12-10, editor Game settings): Team Play's arrows and card
// backgrounds; -1 (unset) = 1P's / 2P's player colour
volatile LONG g_teamColor[2] = {-1, -1};
int TeamColorSetting(int team) { return team == 0 || team == 1 ? int(g_teamColor[team]) : -1; }
void SetTeamColor(int team, int rgb) { if (team == 0 || team == 1) InterlockedExchange(&g_teamColor[team], rgb < 0 ? -1 : (rgb & 0xFFFFFF)); }
uint32_t TeamColorArgb(int team) {
    const int c = TeamColorSetting(team & 1);
    return c >= 0 ? 0xFF000000u | uint32_t(c) : cursor::ColorArgbReal(team & 1) | 0xFF000000u;
}
int ClashLives() { return HeroClash() && !TeamPlay() && !BossClash() ? (int)g_lives : 1; }   // (Team Play: one life - the Lives row is Hero Clash's)
int ClashLivesLeft(int rec) { return rec >= 0 && rec < 6 ? (int)g_livesLeft[rec] : 0; }
void SetClashLivesLeft(int rec, int n) { if (rec >= 0 && rec < 6) InterlockedExchange(&g_livesLeft[rec], n); }
bool PauseMenuOpen() { return g_pauseState != 0 && GetTickCount() - g_pauseSeen < 150; }
void SetClashFighters(int n) { g_clashFighters = n < 2 ? 2 : n > 6 ? 6 : n; }
int VersusSize(int mode, int side) {
    if (mode < 0 || mode >= kVsCount) return 3;
    if (mode == kVsHeroClash && g_teamPlay) return g_teamSize[side ? 1 : 0];   // Team Play: the two teams' sizes
    if (mode == kVsHeroClash) return side ? ClashFighters() / 2 : (ClashFighters() + 1) / 2;
    return side ? kVsModes[mode].right : kVsModes[mode].left;
}
int ArcadeHeroes() { return ArcadeLaunch() ? (int)g_arcHeroes : 3; }
int TeamPicks(int mode, int side) {
    // Arcade (no Versus mode): the player team (side 0) takes Heroes picks, the CPU team always 3.
    if (mode < 0 && ArcadeLaunch()) return side == 0 ? ArcadeHeroes() : 3;
    int n = VersusSize(mode, side);
    if (mode < 0 || mode >= kVsCount || g_matchType == kMatchSimultaneous) return n;
    n *= g_fighters + 1;
    return n > 3 ? 3 : n;
}
bool Tournament() { return g_tourney != 0 && g_arcade == 0 && g_vsMode == kTeams3v3; }
bool TournamentChosen() { return TourneyChosen(); }
bool LosersBracket() { return Tournament() && g_losers != 0; }
bool RoundRobin() { return Tournament() && g_robin != 0; }
bool RoundRobinChosen() { return TourneyChosen() && g_val[kRowFormat] == 1; }
bool NewTeams() { return RoundRobin() && g_repick != 0; }
bool OneAtATime() { return Tournament() && g_oneByOne != 0; }
bool RatioMatch() {   // (Team Play runs as Hero Clash with its own team sizes)
    if (g_ratio == 0) return false;
    if (g_arcade != 0) return ArcadeHeroes() < 3;   // (the player team is side 0, the CPU team always has 3)
    return TeamPlay() ? g_teamSize[0] != g_teamSize[1] : Uneven(g_vsMode);
}
int RatioSize(int side) {   // heroes on a team, for the ratio
    if (g_arcade != 0) return (side & 1) == 0 ? ArcadeHeroes() : 3;
    return VersusSize(g_vsMode, side & 1);
}
bool HealthRatio(int side, int* num, int* den) {
    *num = *den = 1;
    if (!RatioMatch()) return false;
    const int own = RatioSize(side), other = RatioSize(side ^ 1);
    if (own >= other) return false;
    *num = other; *den = own;
    return true;
}
bool HeroClash() { return g_vsMode == kVsHeroClash || g_arcBrawlLive != 0; }
int g_clashFacing = kFaceBoth;
int ClashFacing() { return g_clashFacing; }
void SetClashFacing(int mode) { g_clashFacing = mode < kFaceStick || mode > kFaceBoth ? kFaceBoth : mode; }
const char* VersusLabel(int mode) {
    return mode >= 0 && mode < kVsCount ? kVsModes[mode].label : "3 vs 3";
}

namespace {
// True when the game's menu.arc contains the 8-tile carousel (entry names are stored uncompressed).
bool MenuArcHasRing8() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash) return false;
    wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), L"nativeDX11x64\\arc\\pc\\menu.arc");
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    static char buf[0x8000];
    DWORD got = 0;
    ReadFile(f, buf, sizeof(buf), &got, nullptr);
    CloseHandle(f);
    // The dual archive (src\tools\menuarc_dual.py): the original layout under game_select_2 and the 8-tile
    // one under game_select_8 (entry names are stored uncompressed in the header).
    const char* key = "13_gameSelect\\game_select_8";
    size_t kl = strlen(key);
    for (DWORD i = 0; i + kl <= got; i++)
        if (memcmp(buf + i, key, kl) == 0) return true;
    return false;
}

// Both carousels exist; each Select Game screen picks one right before its init loads the layout: offline
// the 8-tile layout (game_select_8) with the 8-slot sequence tables, Online Play (High Score Challenge) the
// game's own layout and tables. Layout path = the string the init passes (0x1408ED590), its last digit at
// 0x1408ED5B4 is switched between '2' and '8' (same length).
constexpr uintptr_t kLayoutDigit = 0x1408ED5B4;
uint32_t g_seqOrig[3][7];
bool g_seqSaved = false;

// Game id -> carousel sequences for the 8-slot ring (MvC2 = 5, Party = 6 (virtual), Punisher = 7), or the
// game's own tables.
bool SetRing(bool eight) {
    if (!g_seqSaved) return false;
    uint32_t t[3][7];   // hide, move, idle
    if (eight) {
        for (int g = 0; g < 7; g++) {
            int r = g <= 5 ? g : 7;
            t[1][g] = kSeqR + (r ? r : kRing) - 1;
            t[2][g] = kSeqL + (kRing - r) - 1;
            t[0][g] = kSeqG + r;
        }
    } else {
        memcpy(t, g_seqOrig, sizeof(t));
    }
    auto* path = reinterpret_cast<char*>(kLayoutDigit - 12);   // "game_select_N"
    if (memcmp(path, "game_select_", 12) != 0 || (path[12] != '2' && path[12] != '8')) return false;
    DWORD old = 0;
    void* base = reinterpret_cast<void*>(kSeqHide);
    if (!VirtualProtect(base, 0x60, PAGE_READWRITE, &old)) return false;
    memcpy(reinterpret_cast<void*>(kSeqHide), t[0], sizeof(t[0]));
    memcpy(reinterpret_cast<void*>(kSeqMove), t[1], sizeof(t[1]));
    memcpy(reinterpret_cast<void*>(kSeqIdle), t[2], sizeof(t[2]));
    VirtualProtect(base, 0x60, old, &old);
    if (VirtualProtect(path, 16, PAGE_READWRITE, &old)) {
        path[12] = eight ? '8' : '2';
        VirtualProtect(path, 16, old, &old);
    }
    return true;
}
}  // namespace

bool TryInstall() {
    if (g_installed) return true;
    __try {
        auto* vt = reinterpret_cast<uintptr_t*>(kVtable);
        if (vt[8] != kOrigUpdate || vt[5] != kOrigInit) return false;   // not unpacked yet
        auto* idle = reinterpret_cast<uint32_t*>(kSeqIdle);
        if (!g_seqSaved) {
            if (idle[0] != kSeqL + 6 || idle[6] != kSeqL) return false;   // tables not unpacked / unexpected
            memcpy(g_seqOrig[0], reinterpret_cast<void*>(kSeqHide), sizeof(g_seqOrig[0]));
            memcpy(g_seqOrig[1], reinterpret_cast<void*>(kSeqMove), sizeof(g_seqOrig[1]));
            memcpy(g_seqOrig[2], reinterpret_cast<void*>(kSeqIdle), sizeof(g_seqOrig[2]));
            g_seqSaved = true;
        }
        if (MenuArcHasRing8()) {
            g_ring8 = SetRing(true);   // offline default; each Select Game init picks again
            if (g_log) g_log(g_ring8 ? "game select: 8-tile carousel (offline only)" : "game select: carousel switch failed");
        }
        bool popup = InstallModePopup();
        if (g_log) g_log(popup ? "mode popup: Versus sub-modes installed" : "mode popup: unexpected vtable, not hooked");
        bool res = InstallVersusResults();
        if (g_log) g_log(res ? "versus results: hooked" : "versus results: unexpected vtable, not hooked");
        bool pause = InstallPauseMenu();
        if (g_log) g_log(pause ? "pause menu: hooked" : "pause menu: unexpected vtable, not hooked");
        DWORD old = 0;
        if (!VirtualProtect(vt, 16 * sizeof(uintptr_t), PAGE_READWRITE, &old)) return false;
        InterlockedExchangePointer(reinterpret_cast<PVOID*>(&vt[8]), reinterpret_cast<PVOID>(&Update));
        InterlockedExchangePointer(reinterpret_cast<PVOID*>(&vt[5]), reinterpret_cast<PVOID>(&Init));
        VirtualProtect(vt, 16 * sizeof(uintptr_t), old, &old);
        InterlockedExchange(&g_installed, 1);
        if (g_log) g_log("game select: Party Edition entry installed");
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int Choice() { return g_choice; }
long LaunchSerial() { return g_launchSerial; }
bool TakeRematchSame() { return InterlockedExchange(&g_rematchSame, 0) != 0; }
bool OfflineResultsRecently(unsigned long ms) { DWORD t = g_resLastSeen; return t && GetTickCount() - t < ms; }
void SetSessionVanilla(bool on) { InterlockedExchange(&g_sessionVanilla, on ? 1 : 0); }

}  // namespace selgame
