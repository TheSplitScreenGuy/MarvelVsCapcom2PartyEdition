#pragma once
#include <cstdint>
// Collection game-select screen: "Party Edition" entry in the Game list, plus the Versus sub-mode list
// (1 vs 1, 2 vs 2, 3 vs 3, 1 vs 2, ...) shown in the Mode popup after choosing Versus on Party Edition.
namespace selgame {
void SetLog(void (*log)(const char*));
bool TryInstall();   // call repeatedly until it returns true (waits for the exe to be unpacked)
int  Choice();       // -1 no MvC2 launch from the menu yet, 0 vanilla, 1 Party Edition
// Counts every MvC2 launch from the offline Select Game screen. An MvC2 start without a new launch came
// from somewhere else (Online Play: Casual / Ranked / Custom / High Score Challenge) and must stay vanilla.
long LaunchSerial();
// The offline Versus Mode Results screen ran within the last `ms` (Rematch restarts MvC2 from it).
bool OfflineResultsRecently(unsigned long ms);
// "Yes - same characters" was chosen on the Versus results' Rematch row (read once: the flag clears).
bool TakeRematchSame();
// party.cpp: the running MvC2 session is not an offline Select Game launch (or went online) -> the
// collection screens the mod changes (Versus results) stay vanilla too.
void SetSessionVanilla(bool on);

// Versus sub-mode chosen for the last Party Edition launch: index into the list, or -1 when the last
// launch was not Party Edition Versus (Arcade, Training, vanilla, nothing launched yet).
int  VersusMode();
// The last settings-panel launch was Training (not Versus).
bool TrainingLaunch();
// Other Versus Settings rows of the last Party Edition Versus launch (stored only; modes not built yet):
// match type 0 Classic (point player calls assists), 1 Player Assists (off-screen players call their
// own), 2 Simultaneous; screens = monitors 1..3.
int  MatchType();
int  Screens();
// "Heroes per Player": 0 = 1 hero, 1 = 2, 2 = 3. Simultaneous: picks per player in each cell; otherwise
// only offered where players x heroes fits a team of 3 (1 vs 1).
int  Fighters();
// "CPU Opponents" of the last Versus launch: true = Random (CPU fighters get a random character, assist and
// skin), false = Player Picked (a player picks them, as vanilla). Always false for Training.
bool CpuRandom();
// Number of Versus / Training launches from the settings panel so far (a change = a new game starts).
long Launches();
// Fighters (players) per side for a sub-mode index (side 0 = left/P1 team, 1 = right/P2 team), and its
// label ("2 vs 3"). Out-of-range index -> 3 / "3 vs 3" (the classic party mode).
int  VersusModeCount();
int  VersusSize(int mode, int side);
// Ratio (settings row, 2026-12-29): a Tag Team or Team Play match of uneven teams launched with Ratio = Auto. The smaller team's health
// counts num / den times (1 vs 3: 3 / 1, 1 vs 2: 2 / 1, 2 vs 3: 3 / 2); any other team or match: false and 1 / 1.
bool HealthRatio(int side, int* num, int* den);
bool RatioMatch();
int  RatioSize(int side);   // heroes on a team (Versus, Team Play or Arcade)
// Knockout tournament (Players = Tournament, 2026-12-29, tourney.h): it launches as a Simultaneous 3 vs 3. TournamentChosen: the same for the settings as they stand (the Controllers screen before the launch).
bool Tournament();
bool TournamentChosen();
bool RoundRobin();      // the launched tournament is a round robin (robin.h), else a knockout
bool RoundRobinChosen();
bool NewTeams();        // ... everybody picks again before every round
bool OneAtATime();      // its fights are played one after another instead of three at once
bool LosersBracket();   // the launched tournament has a losers bracket (its fights run next to the semifinal and the final)
// Picks (fighters) per side for the select outside Simultaneous: players x heroes per player (max 3).
int  TeamPicks(int mode, int side);
const char* VersusLabel(int mode);
// The last settings-panel launch (Versus or Training) chose Players = Hero Clash (6-hero free-for-all).
bool HeroClash();
// Hero Clash turning for player-driven heroes (editor Game settings, party.ini [clash] facing):
// 0 = right-stick flicks only, 1 = automatic (face the nearest hero, as bots), 2 = both (automatic, a flick
// overrides it for a moment).
enum { kFaceStick = 0, kFaceAuto = 1, kFaceBoth = 2 };
int ClashFacing();
// Hero Clash fighters (2..6, chosen on the controllers screen; party.ini [clash] fighters): players 1..n fight,
// as records 0..n-1 (P1 = record 0 ...): Team 1 holds (n + 1) / 2 of them, Team 2 n / 2; the rest are
// filler picks (VersusSize / TeamPicks follow it, KillFillers keeps them out).
int ClashFighters();
void SetClashFighters(int n);
void SetClashFacing(int mode);
// The collection's pause menu is open (its state byte isn't 0 and its update ran in the last 150 ms).
bool PauseMenuOpen();
// Hero Clash lives (settings row "Lives", 1..5; 1 outside Hero Clash) and the lives each record still has after its
// current one (kept by party.cpp's clash code; customstage's Fight % reads them).
int ClashLives();
// Versus Settings "Abyss Teams": true = Tag Team (tags / assists allowed), false = Boss Chain (default).
bool AbyssTagTeam();
int ClashLivesLeft(int rec);
void SetClashLivesLeft(int rec, int n);
// Win tally of the current Versus session (future-work item 15; reset by every launch from the settings panel).
// party.cpp calls NoteMatchEnd once per match as the win pose starts: winMask bit = seat that won (0 = draw),
// inMask = seats in the match, ch = character id of each seat's record. The Versus results screen shows it.
void NoteMatchEnd(unsigned winMask, unsigned inMask, const int ch[6]);
// The match is a tag-team / Hero Clash party Versus match (not Simultaneous, not Training or vanilla).
bool TallyMatch();// Team Play (Match row, future-work item 27): the launch runs as a Hero Clash fight (HeroClash() is true, ClashFighters()
// = both teams) with team rules: no hits between teammates, targets on the other team, a team wipe ends it.
bool TeamPlay();
// Boss Clash (Players row, 2026-12-30): the launch runs as a Hero Clash of six (HeroClash() is true), record kBossRec (2P, the right seat of
// the Controllers screen) against the five others. SameSide: these two records don't fight each other in this fight.
constexpr int kBossRec = 1;
int BossDamage();      // percent, 100 outside Boss Clash
int BossMeter();
int BossHealth();      // percent of a challenger's health (300 = the default)
int BossBlocking();    // 0 never, 1 only while its armor is broken, 2 always
int BossChallengers(); // 1..5 (the Controllers screen's LB / RB); records 0, 2, 3 .. without the boss
void SetBossChallengers(int n);
bool BossClash();
float BossSize();   // Boss Clash: 1 to 3 (1 in every other mode)
// The boss's settings (chosen on the boss screen after the picks, vsel; kept in party.ini [clash]): 0 size, 1 damage, 2 meter gain (percent), 3 blocking, 4 hypers it takes to break the armor, 5 what breaks it (0 hypers, 1 damage), 6 the damage
// it takes (percent of the boss's health), 7 seconds until it is back, 8 health (percent of a challenger's). Rows on the boss screen: 0, 8, 1..3, 5, then 4 or 6, 7 (BossRowSet).
constexpr int kBossSetN = 9;
int BossSet(int r);
int BossArmor();     // hypers to break the armor, 1..5
int BossArmorDmg();  // > 0: damage breaks it instead, after this percent of the boss's health
int BossArmorBack();   // frames until a broken armor is back
constexpr int kBossRowN = 8;
inline int BossRowSet(int row, int by) { return row == 0 ? 0 : row == 1 ? 8 : row < 5 ? row - 1 : row == 5 ? 5 : row == 7 ? 7 : by ? 6 : 4; }
void SetBossSet(int r, int pct);
void StepBossSet(int r, int dir);              // the next / last value of the row
const char* BossSetLabel(int r);
const char* BossSetValue(int r, int pct);      // "1.5X"
const char* BossSetHelp(int r);
void LoadBossSet(const wchar_t* ini);
void SaveBossSet();
bool InfiniteTimer();   // Versus Settings "Timer: Infinite" (party.cpp HoldTimer)
bool SameSide(int i, int j);
// ---- Party Edition Arcade (TheSplitScreenGuy 2026-12-19) ----
// The last launch was Party Edition Arcade through the Arcade Settings list (+ Controllers screen, Team 1 only).
// MatchType() then holds its Assist Calls (0 On-screen Player, 1 Each Player); VersusMode() stays -1.
bool ArcadeLaunch();
int  ArcadePlayers();       // Players row 1..3 (Team 1 seats on the Controllers screen)
// Heroes row 1..3 (>= ArcadePlayers; 3 outside Arcade): the player team's picks (TeamPicks side 0); the rest of the
// three slots are fillers kept KO'd. The CPU team always has 3.
int  ArcadeHeroes();
bool ArcadeBrawl();         // Match = Team Brawl (every hero at once vs the CPU team; never the Abyss match)
bool ArcadeRandomStages();  // Stages = Random Stages (the final stage always stays the game's)
int  ArcadeStagePool();     // 0 MvC2 Stages (the MVC2 tab), 1 All Stages, 2 Favorites
// party.cpp, every step: an arcade Team Brawl fight is on. While set, HeroClash() and TeamPlay() are true and
// ClashFighters() is Heroes + 3 (the Hero Clash / Team Play fight code runs it).
void SetArcadeBrawlLive(bool on);
bool ArcadeBrawlLive();
// Record rec (0..5) has a fighter in this Hero Clash / Team Play fight (uneven Team Play leaves gaps).
bool ClashSeat(int rec);
// Team Play: a coloured arrow with the player number over each fighter ([clash] teamArrows, default on).
bool TeamArrows();
void SetTeamArrows(bool on);
// Boss Clash: the super armor's shine, flashes and glass burst on the boss's sprite ([clash] bossArmorFx, default on; the crystal on the card stays).
bool ArmorFx();
void SetArmorFx(bool on);
// Team Play colours ([clash] team1Color / team2Color, rrggbb): -1 = the 1P / 2P player colour. TeamColorArgb(0 or 1)
// = the colour in use (team 1 = side 0).
int TeamColorSetting(int team);
void SetTeamColor(int team, int rgb);
uint32_t TeamColorArgb(int team);
}
