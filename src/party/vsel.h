// Party-mode character select: every player gets a mod-owned cursor; MvC2's real cursors only enter the
// finished picks (auto-feeder).
//
// Per team (side), slot k belongs to player side + 2k (P1/P3/P5, P2/P4/P6). A slot whose owner has no
// controller is handled by the first connected teammate (after their own slot).
//   1. Chars:  everyone browses the grid with their own cursor and locks a character (attack button;
//              A1/A2 = back / unlock).
//   2. Assist: once all three characters are locked, assist types are chosen one turn at a time in slot
//              order (up/down + attack). A1/A2 unlocks the turn player's character (back to step 1).
//   3. Commit: the feeder drives the side's real cursor through picks 1..3 with the locked choices.
// Sides with no connected player are left to the game.
#pragma once
#include <cstdint>
#include <vector>
#include "customstage.h"
#include "presets.h"
#include "selgame.h"

namespace vsel {

enum class State { Browse, Menu, Locked };
// Chars -> Assist (turns; the 3rd confirm is held back) -> Colors (everyone picks a colour set) ->
// Commit (held confirm released) -> Done (all three picks entered).
enum class Phase { None, Chars, Assist, Colors, Commit, Done };

struct View {          // read-only view of one slot (index = owner player 0..5)
    bool active;       // slot is handled by someone (team managed)
    int picker;        // player (0..5) controlling this slot, -1 if none
    int x, y;          // grid cell
    int charId;        // character under the cursor (-1 = empty cell)
    State state;       // Browse = choosing a character, Menu = choosing assist (its turn), Locked
    int menu;          // highlighted assist type (0..2) while choosing
    int lockId, lockAssist;
    bool assistDone;   // assist type chosen
    bool fed;          // committed into the game
    int colorSet;      // chosen / highlighted colour set (0..5)
    bool colorLocked;  // colour confirmed
    bool colorTurn;    // this slot's grid is the one its picker is currently steering
    bool waiting;      // character phase: a teammate runs this slot but is still on another one (hidden)
    bool bot;          // a CPU fighter whose picks are random (picker = -1)
    bool rndSkin;      // the skin list is on its RANDOM row (row 0; colour set rows follow)
};

// "?" random box: the empty grid cell above Ken, left of Jill (TheSplitScreenGuy 2026-11-25); locking it gives a random character.
constexpr int kRandomX = 0, kRandomY = 1;

// Abyss boss forms as playable characters (TheSplitScreenGuy 2026-12-14): three of the grid's empty corners. MvC2's own
// grid has nothing there, so these picks are entered as a placeholder character and the record's +0x6C0
// gets the Abyss id after the commit (same path as duplicates). {x, y, character id}
constexpr int kBossCells[3][3] = {{0, 6, 0x18}, {0, 7, 0x19}, {7, 6, 0x1A}};
inline bool IsBoss(int id) { return id >= 0x18 && id <= 0x1A; }
// The Abyss id the side's name banner should name (selui draws "ABYSS n" over it), or -1.
int BannerBoss(int side);
// A player picked an Abyss form for this side in the last party select (party mode only; never the arcade boss).
bool BossPicked(int side);
// The Abyss cells are on in this select (Party Edition Versus / Training): selui draws their sphere tiles.
bool BossCellsOn();

// Per frame, before routing (game thread). inSelect = character select active in party mode.
void Update(bool inSelect, void (*log)(const char*));

// Side input for the real cursor while selecting. Returns true and sets *word when the select logic
// decides this side's input (feeder output, or "wait" = 0). Returns false to use normal routing.
bool SideWord(int side, int pickCount, uint32_t* word);

View Get(int slotOwner);     // 0..5
Phase TeamPhase(int side);
int AssistTurn(int side);    // owner player whose assist turn it is, or -1

// True while the auto-feeder is driving this side's real cursor (entering a locked pick).
bool FeederBusy(int side);

// True when the side is run by the mod (its real cursor is only a helper and should be hidden).
bool Managed(int side);

// The collection's game speed setting "Free Select" (mode +0x49 = 4; a player's report 2026-12-30: "the screen remains on
// character select"): the first team to finish its picks gets MvC2's speed menu, and the select only ends once that team
// presses a button. True while it waits: *word = what answers it - that team's players, and it confirms itself when the
// team has none (its input is blocked: the select hung) or after 20 s without an answer.
bool SpeedMenuWord(int side, uint32_t* word);
// That menu is open for a team with players: selui shows it (a team of one or two heroes had it hidden with its fillers' menus).
bool SpeedMenuOpen(int side);
bool SpeedMenuHidden(int side);   // Simultaneous: only the first match shows it, the others follow
bool SpeedPending(int side);   // "Free Select": this locked team's speed menu is still to come or open

// Fighters on this side for the current/last party select (Versus sub-mode; 3 otherwise). Pick slots
// >= size are fillers: entered by the mod, KO'd from the start of the match.
int TeamSize(int side);
// Party mode on (set every step by party.cpp); TeamSize is 3 whenever it is off (vanilla).
void SetPartyActive(bool on);

// Simultaneous: one select state per match. Everything above works on the current instance
// (0 = the normal select). CopyInstance duplicates a state (e.g. when a select is split).
constexpr int kInstances = 3;
void SetInstance(int k);
int Instance();
void CopyInstance(int to, int from);
// Team size for every side of selects started from now on (1..3; 0 = Versus Settings' Teams).
void SetSizeOverride(int n);

// Simultaneous follow-up match: the next select start (instance 0) uses these team sizes and has slot s
// of each side (s < size) already locked to charId with colour colorSet (and Player Assists rules: no
// assist turns); nobody's input changes it, the feeder just enters it.
struct PresetPick { int charId; int colorSet; };
void SetPreset(const int size[2], const PresetPick picks[2][3]);
bool LineupBoth();      // a whole line-up was loaded for a team nobody plays: both teams pick at once (Opponent Human for the select)
bool PresetRunning();   // the current select is a preset one
// The next preset select skips MvC2's select screen: its picks are written straight into the select
// state at the start of the select's player stage (rematch with the same characters).
void SetPresetSkip(bool on);
// Simultaneous "Yes - same characters" (2026-12-26): every cell's picks (characters, colours, assist types, game speed) are
// kept as its select ends; ReplaySplit makes the next select split enter them again and skip the select screens, on
// the same stage. False = not every one of the `cells` cells has complete picks of `size` heroes per player.
bool ReplaySplit(int cells, int size);
// Knockout tournament: KeepRound keeps round 1's picks (all three cells); ReplayPairs makes the next split of `cells` cells
// enter them again, with players[cell][side] = whose picks (0..5, their round 1 seat).
void KeepRound();
bool ReplayPairs(int cells, const int players[3][2]);
void ReplayNone();   // the next split picks for itself (round robin, new teams each round)
void ForgetSplit(bool replay);   // drop the kept picks (a new split starts); replay = also a replay not used yet
bool AnyInSelect();              // any instance's select is running
// Game speed for a skipped select (mode +0x89 of the replayed match: 0 normal, 1 / 2 turbo; -1 = leave).
void SetPresetSpeed(int speed);
// The character / colour slot owner `owner` locked in the current instance's last select (kept after
// the select ends). False if none.
bool LastPick(int owner, int* charId, int* colorSet);

// ---- Presets panel (presets.h; drawn by presetui) ---------------------------------------------------
// The team's lead player (first slot's picker) opens it with LB while the team is still choosing
// characters; up/down/left/right move, A loads the highlighted preset (characters, skins, assist types
// locked as if picked), B / LB close. After the team has locked everything, Y saves it as a preset.
struct PanelView {
    bool canOpen;     // "LB: Presets" prompt
    bool open;
    float slide;      // 0 closed .. 1 fully out
    int lead;         // player (0..5) who steers it, -1 none
    int size;         // preset size of the list shown (the team size; Hero Clash: the tab's size)
    int list;         // its list id (presets.h: the size, or Boss Clash's own lists)
    int nTabs;        // Hero Clash: preset sizes the lead can switch between with LB / RB (1 = no tabs)
    int tabs[3];      // their sizes (1 hero, the team, the whole line-up)
    int tab;          // the one shown
    bool canSaveAll;  // Hero Clash (side 0 only): "RB: save all n fighters as a preset"
    int saveAllMsg;   // 0 none, 1 saved, 2 already saved, 3 failed (whole line-up)
    int total;        // fighters in the whole line-up
    int sel;          // highlighted preset
    bool canSave;     // "Y: Save team as preset" prompt
    int saveMsg;      // 0 none, 1 saved, 2 already saved, 3 failed (shown for a while after Y)
    bool loaded;      // this team's picks came from a preset
    bool saveX;       // saved with X instead of Y (picked by a player of the other team)
};
PanelView Panel(int side);

// ---- The boss screen (Boss Clash, TheSplitScreenGuy 2026-12-30: "a new screen similar to the stage select and music select") ----
// After the last pick is locked, before the stage selector: the boss's size, damage, meter gain and blocking (selgame::BossSet) with a
// picture of the boss at that size, and the boss presets (character + skin + these settings; presets.h kBossList). X saves the boss as a
// preset, Y the challengers (kChalList + n). The lead players steer it; B on the stage selector comes back here.
struct BossView {
    bool open;
    bool list;       // the presets list is open
    int sel;         // 0 PRESET, 1..kBossRowN the settings (selgame::BossRowSet), kBossRows - 1 START; in the list: the preset
    int frames, mover, leads[2];
    presets::Pick boss, hero;   // the boss as chosen (or the highlighted preset's), and the first challenger beside it
    int set[selgame::kBossSetN];   // the settings shown (percent; the highlighted preset's in the list)
    int preset;      // the preset these are (index into List(kBossList)), -1 = none
    const char* msg; // a note for a moment ("SAVED ..."), nullptr = none
};
constexpr int kBossRows = selgame::kBossRowN + 2;
BossView Boss();


// ---- Stage selector (stages.h; drawn by stageui) ----------------------------------------------------
// Party Edition Versus / Training selects (not Arcade, not preset selects): when the last team still
// choosing has locked every colour, its held last confirm stays unsent and the stage selector opens. Both
// teams' lead players move one shared cursor (d-pad / stick); the first A (or attack button) confirms. The
// chosen stage is written into S+0x6D04 from the select's end until the match loader has read it. A
// same-characters rematch (skipped select) replays the last stage played.
// Two tabs (TheSplitScreenGuy 2026-12-05), LB / RB: MVC2 (the game's stages) and CUSTOM (customstage.h; picking one loads
// the stage it is built on and draws the custom one over it for that match).
struct StageView {
    bool open;
    bool waiting;     // Simultaneous cell 2 / 3: its teams are done, waiting for cell 1's stage choice
    int waitMatch = 1;  // the match that chooses (1..3)
    int waitStep = 0;   // what cell 1 is at while this one waits: 0 stage, 1 music, 2 Danger Room settings, 3 all chosen (One at a Time: the other pairs still pick)
    int tab;          // music game id: 0 MVC2 (the game's stages), 1 X-MEN .. 6 PUNISHER, 7 CUSTOM (custom stages)
    int csel;         // a custom stage tab: index into TabStages(tab)
    int msel;         // MVC2 / FAVORITES tab: -1 = on the game's own stages (sel), else a custom stage (TabStages(tab) index)
    int sel;         // 0 = RANDOM, 1..stages::kCount = stages::kList[sel - 1] (FAVORITES: its own cursor)
    int frames;       // frames since it opened (fade-in)
    int mover;        // player (0..5) who moved / confirmed last, -1 none yet
    int leads[2];     // players steering it (-1 none)
    int floorN;       // floor panel (2026-12-21): > 1 = open on TabStages(floorTab)[floorIdx] with floorN floors, floorSel the cursor (0 = floor 1)
    int floorSel, floorTab, floorIdx, floorFrames;
};
StageView Stage();
// The custom stage under the cursor (or in the open floor panel) has "platformsAlways": Y / PLATFORMS doesn't count there.
bool PlatformsAlwaysHere();
// The stages this select offers (each stage's "plays" setting vs Hero Clash / not): MvC2 grid cells into out
// (0 = RANDOM, then 1 + stages::kList index; room for stages::kCount + 1) -> count; the CUSTOM tab's list.
// StageView::csel indexes TabStages(StageView::tab).
int StageCells(int* out);
const std::vector<customstage::Entry>& CustomStages();             // offered in this mode (all tabs)
// Tabs (TheSplitScreenGuy 2026-12-09): MVC2, then each collection game with stages here (custom stages' stage.json "tabs",
// e.g. the converted X-Men COTA stages under X-MEN), then CUSTOM. StageTabs -> count (out: music::kGames room).
const std::vector<customstage::Entry>& TabStages(int tab);
int StageTabs(int* out);
constexpr int kStageTabMax = customstage::kMaxTabs;   // stage tab ids (customstage::TabId; 10 = kTabFav); room StageTabs needs
const char* StageTabName(int tab);   // "* FAVORITES", "MVC2", "CUSTOM", then any custom tab's name
// FAVORITES tab (TheSplitScreenGuy 2026-12-16): the stages starred with X on the selector, MvC2's first (like the MVC2 tab: a
// grid of the game's stages, then custom ones). Saved in <game>\party_stages\favorites.ini (not in presets).
constexpr int kTabFav = 10;
// The grid tabs' MvC2 cells (MVC2: StageCells; FAVORITES: the starred ones offered in this mode, no RANDOM).
int TabCells(int tab, int* out);
bool IsFavStage(int stageId);                  // an MvC2 stage id (stages::kList[].id)
bool IsFavCustom(const std::string& id);       // a custom stage id
int FavGen();                                  // changes whenever a star is added / taken off
// Party Edition Arcade random stages (TheSplitScreenGuy 2026-12-19): a random custom stage of the pool (selgame::ArcadeStagePool:
// 0 the MVC2 tab's rebuilt stages, 1 every stage, 2 favourites -> 0 when none). Returns the MvC2 stage to load (the
// custom stage's base) and its id in *custom; -1 = nothing to pick (the list isn't read yet / empty).
int ArcadeRandomStage(int pool, std::string* custom);
// Arcade Order: the MVC2 tab's rebuilt copy of built-in stage `base` in *custom; false = none (built-in plays).
bool ArcadeRebuiltStage(int base, std::string* custom);
// Music selector (music.h), opens after the stage is chosen; rows = music::Entries().
struct MusicView {
    bool open;
    int sel;          // row of music::Entries(tab)
    int tab;          // music::Track::game shown (LB / RB)
    int frames;       // since it opened
    int mover;        // player who moved / confirmed last, -1 none
    int leads[2];
    int stage;        // the chosen stage id (-1 none)
    bool dr;          // the Danger Room screens instead of the list (DrRows)
    int drPage;       // 0 STAGES, 1 MUSIC (LB / RB)
    int drSub;        // -1 the page's main rows, else the stage tab / music game whose own list is open
};
MusicView Music();
// Danger Room screens (TheSplitScreenGuy 2026-12-17): after picking a Danger Room stage, two pages - STAGES (floor breaks /
// favourites / time per stage, then each stage tab with a check box and its own list of stages) and MUSIC (each
// game's songs, the same way) - instead of the music list. Saved in party_stages\dangerroom.ini (drset.h).
struct DrRow {
    std::string label, value;
    int check = -1;      // -1 no box, 0 off, 1 on, 2 some on
    bool more = false;   // has its own list (RIGHT opens it)
    bool start = false;  // the START row
};
std::vector<DrRow> DrRows();
int DrSel();
std::string DrHeading();   // e.g. "DANGER ROOM - X-MEN STAGES"
std::string DrCount();     // e.g. "38 STAGES IN THE ROTATION"

// True while the game's assist menu is open for a pick the mod confirms by itself (a filler, or the lone
// fighter of a one-fighter team): selui hides that menu.
bool AutoTurn(int side);
// True while either smaller team's hidden filler pick is being entered (its assist turn, or the release of
// the held last pick when that is a filler): the select screen's own sounds are muted then (sndrep).
bool AutoPicking();
// The party select of the current instance is running (from its first frame; team phases may still be None).
bool InSelect();
// The same for one side: the game's (hidden) cursor is entering one of its filler picks.
bool FillerTurn(int side);

}  // namespace vsel
