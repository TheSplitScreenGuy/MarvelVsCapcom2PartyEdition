// MvC2 Party Mode - in-game DLL (loaded as xinput1_3.dll from the game folder).
//
// How it works:
//   The collection runs each emulated MvC2 frame by calling the step function pointer stored at
//   machine+0x10. Right before that call it has written this frame's input words into
//   machine->cur[0] (P1) and cur[1] (P2). We replace that pointer with OnStep(), which can
//   rewrite cur[0]/cur[1] and then calls the original step.
//
// Safety rules:
//   - Only swap the pointer if it currently equals the known MvC2 step address and the game id is 7
//     (any other exe version or game: do nothing).
//   - Offline only: if the rollback session is active (online match), pass input through untouched.
//   - Restore the original pointer on unload.
#include <windows.h>
#include <tlhelp32.h>
#include <intrin.h>
#include <cstdio>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <string>
#include <algorithm>
#include <unordered_map>
#include <vector>
#include "gpuab.h"
#include "platdefaults.h"
#include "game.h"
#include "cursor.h"
#include "gfx.h"
#include "input.h"
#include "onebtn.h"
#include "overlay.h"
#include "vsel.h"
#include "selui.h"
#include "sprcap.h"
#include "editsrv.h"
#include "skins.h"
#include "selgame.h"
#include "sndrep.h"
#include "stagesnd.h"
#include "presets.h"
#include "fxcolors.h"
#include "stageui.h"
#include "music.h"
#include "drset.h"
#include "artrep.h"
#include "simul.h"
#include "tourney.h"
#include "robin.h"
#include "monitors.h"
#include "assign.h"
#include "testkeys.h"
#include "menuovl.h"
#include "colfont.h"
#include "sprdata.h"
#include "shadow.h"
#include "atmos.h"
#include "shaderfx.h"
#include "stagecfg.h"
#include "stagelight.h"
#include "crystal.h"
#include "glassfx.h"
#include "hyperbg.h"
#include "selfx.h"
#include "customstage.h"
#include "pacing.h"
#include "logdir.h"

namespace {
uint32_t HyperRecColor(int rec);   // below: colour of the player behind a fighter record (hyperbg)

// (the log: <logs>\party.log, partylog::Dir() - logdir.h; 2026-12-19: no user folder compiled in)

using StepFn = void (*)();

StepFn            g_origStep = nullptr;
volatile LONG     g_installed = 0;
volatile LONG     g_stop = 0;
HANDLE            g_thread = nullptr;
SRWLOCK           g_logLock = SRWLOCK_INIT;

HMODULE           g_self = nullptr;

enum class Mode { Off, Direct, Party };
const char* ModeName(Mode m) { return m == Mode::Off ? "off" : m == Mode::Direct ? "direct" : "party"; }

// Per-frame state (game thread only).
uint64_t g_frame = 0;
Mode     g_mode = Mode::Party;
Mode     g_partyMode = Mode::Party;   // mode used for a "Party Edition" launch (party.ini mode, never off)
int      g_lastChoice = -1;          // last game-select choice seen (selgame::Choice)
bool     g_f9Down = false;
char     g_lastState[256] = {};
volatile LONG g_inputReady = 0;
bool     g_cursorColors = true;   // party.ini [general] cursorColors=0 disables
bool     g_artLog = false;        // party.ini [debug] artlog=1: log character art uploads (InstallArtLog)
volatile bool g_gameRestarted = false;   // the watcher re-installed the step hook (MvC2 started again)
// This MvC2 session must stay vanilla: it wasn't launched from the offline Select Game screen (Online Play)
// or an online session was seen in it. Cleared by the next offline launch (watcher).
volatile LONG g_sessionVanilla = 0;
void InstallArtLog();
void InstallTexFill();

void LogWriteNow(const std::string& text);
// The log queue: lines collected under a lock, written in batches by one thread.
SRWLOCK g_logQLock = SRWLOCK_INIT;
std::string g_logQ;
HANDLE g_logEvent = nullptr;
DWORD WINAPI LogWriter(LPVOID) {
    for (;;) {
        WaitForSingleObject(g_logEvent, 200);
        std::string batch;
        AcquireSRWLockExclusive(&g_logQLock);
        batch.swap(g_logQ);
        ReleaseSRWLockExclusive(&g_logQLock);
        if (!batch.empty()) LogWriteNow(batch);
    }
}
void LogQueue(const char* line) {
    static LONG started = 0;
    if (InterlockedCompareExchange(&started, 1, 0) == 0) {
        g_logEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        HANDLE t = CreateThread(nullptr, 0, LogWriter, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
        else InterlockedExchange(&started, 2);   // (no thread: write directly below)
    }
    if (started == 2 || !g_logEvent) { LogWriteNow(std::string(line) + "\r\n"); return; }
    AcquireSRWLockExclusive(&g_logQLock);
    g_logQ += line;
    g_logQ += "\r\n";
    const bool big = g_logQ.size() > 64 * 1024;
    ReleaseSRWLockExclusive(&g_logQLock);
    if (big) SetEvent(g_logEvent);
}

void Log(const char* fmt, ...) {
    char buf[1024];
    SYSTEMTIME st; GetLocalTime(&st);
    int n = _snprintf_s(buf, sizeof(buf), _TRUNCATE, "[%02d:%02d:%02d.%03d] ",
                        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf + n, sizeof(buf) - n, _TRUNCATE, fmt, ap);
    va_end(ap);
    // Queued, written by a background thread (2026-12-04: on the Steam Deck a log line written from the draw thread
    // stalled a frame for 759 ms - the log sits on the SD card, and open / write / close there can block under
    // Proton). Lines are appended in order; the writer flushes every 200 ms.
    LogQueue(buf);
}
void LogWriteNow(const std::string& text) {
    AcquireSRWLockExclusive(&g_logLock);
    // <game>\logs, or on the dev PC the folder <game>\party_logdir.txt names (logdir.h)
    static std::wstring path;
    // A fresh log every launch (TheSplitScreenGuy 2026-12-21: "it should really clear it out every time the game
    // launches"; it had grown to 100 MB): the first write of this run empties the file.
    static bool fresh = true;
    if (path.empty()) path = partylog::Path(L"party.log");
    HANDLE f = CreateFileW(path.c_str(), FILE_APPEND_DATA | (fresh ? GENERIC_WRITE : 0), FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, fresh ? CREATE_ALWAYS : OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) fresh = false;
    if (f != INVALID_HANDLE_VALUE) {
        DWORD w;
        WriteFile(f, text.data(), (DWORD)text.size(), &w, nullptr);
        CloseHandle(f);
    }
    ReleaseSRWLockExclusive(&g_logLock);
}

template <typename T> T Read(uintptr_t a) { return *reinterpret_cast<T*>(a); }

uint8_t* Machine() { return Read<uint8_t*>(game::kMachinePtr); }

bool Online() { return Read<uintptr_t>(game::kSessionPtr) != 0; }

// Point character object for side 0/1, or nullptr outside a match.
uint8_t* PointChar(int side) {
    uintptr_t tbl = Read<uintptr_t>(game::kTeamTablePtr);
    if (!tbl) return nullptr;
    return Read<uint8_t*>(tbl + game::kTeamFirst + side * game::kSideStride);
}

// Snapshot of who is on point (and which player controls it), as text, for change logging.
void DescribePoint(char* out, size_t n) {
    __try {
        uint8_t* p1 = PointChar(0);
        uint8_t* p2 = PointChar(1);
        if (!p1 || !p2) { _snprintf_s(out, n, _TRUNCATE, "no team table"); return; }
        int s1 = p1[game::kCharPickSlot], s2 = p2[game::kCharPickSlot];
        int o1 = s1 * 2, o2 = s2 * 2 + 1;  // owners (0-based players)
        _snprintf_s(out, n, _TRUNCATE,
                    "P1 point id=%02X slot=%d order=%d (player %d%s) | P2 point id=%02X slot=%d order=%d (player %d%s)",
                    p1[game::kCharId], s1, p1[game::kCharOrder], o1 + 1, input::Connected(o1) ? "" : ", no pad -> teammate",
                    p2[game::kCharId], s2, p2[game::kCharOrder], o2 + 1, input::Connected(o2) ? "" : ", no pad -> teammate");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        _snprintf_s(out, n, _TRUNCATE, "team table unreadable");
    }
}

void LogLine(const char* s) { Log("%s", s); }

// Loads party.ini from the DLL's folder and starts the controller thread.
void StartInput() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(g_self, path, MAX_PATH);
    std::wstring dir = path;
    dir = dir.substr(0, dir.find_last_of(L"\\/"));
    std::wstring mode, note;
    input::Config cfg = input::LoadConfig(dir, &mode, &note);
    if (!note.empty()) Log("%ls", note.c_str());
    g_mode = mode == L"off" ? Mode::Off : mode == L"direct" ? Mode::Direct : Mode::Party;
    g_partyMode = g_mode == Mode::Off ? Mode::Party : g_mode;
    selgame::SetLog(LogLine);
    assign::SetLog(LogLine);
    menuovl::SetLog(LogLine);
    testkeys::SetLog(LogLine);
    colfont::SetLog(LogLine);
    std::wstring ini = dir + L"\\party.ini";
    sprcap::SetCacheDir(dir + L"\\party_cache\\idle");
    skins::SetDir(dir + L"\\party_palettes");
    skins::SetRandomPalette(GetPrivateProfileIntW(L"select", L"randomPalette", 1, ini.c_str()) != 0);
    selgame::SetTeamArrows(GetPrivateProfileIntW(L"clash", L"teamArrows", 1, ini.c_str()) != 0);
    selgame::SetArmorFx(GetPrivateProfileIntW(L"clash", L"bossArmorFx", 1, ini.c_str()) != 0);
    music::SetSongBanner(GetPrivateProfileIntW(L"music", L"songBanner", 1, ini.c_str()) != 0);
    selfx::SetEnabled(GetPrivateProfileIntW(L"select", L"sphereFx", 1, ini.c_str()) != 0);   // select sphere colours + disco beams
    music::SetTestSongSecs(GetPrivateProfileIntW(L"debug", L"songSecs", 0, ini.c_str()));
    for (int tm = 0; tm < 2; tm++) {   // [clash] team1Color / team2Color = rrggbb (empty = the player colour)
        wchar_t v[16] = {};
        GetPrivateProfileStringW(L"clash", tm ? L"team2Color" : L"team1Color", L"", v, 16, ini.c_str());
        wchar_t* e = nullptr;
        const long c = wcstol(v[0] == L'#' ? v + 1 : v, &e, 16);
        selgame::SetTeamColor(tm, v[0] && e && !*e ? int(c) : -1);
    }
    skins::SetLog(LogLine);
    selui::SetLog(LogLine);
    sndrep::SetDir(dir + L"\\party_palettes");
    artrep::SetDir(dir + L"\\party_palettes");
    fxcolors::SetLog(LogLine); fxcolors::SetFile(dir + L"\\party_fxcolors.json");   // effect colours (helpers shaded, effects glow)
    presets::SetPath(dir + L"\\party_presets.json");   // character presets (select LB panel, editor Presets page)
    presets::SetLog(LogLine);
    stageui::SetDir(dir);   // stage selector thumbnails (<game>\party_stages)
    stageui::SetLog(LogLine);
    music::SetDir(dir);     // stage music choice: custom tracks in <game>\party_music
    selfx::SetGameDir(dir.c_str()); selfx::SetLog(LogLine);   // select sphere colours + disco beams
    drset::SetDir(dir);     // Danger Room screens: party_stages\dangerroom.ini
    music::SetLog(LogLine);
    sndrep::SetLog(LogLine);
    stagesnd::SetLog(LogLine);
    artrep::SetLog(LogLine);
    simul::SetLog(LogLine);
    onebtn::SetLog(LogLine);
    monitors::SetLog(LogLine);
    {
        // [simul] layout = side | stacked, fit = letterbox | stretch (split screen for Simultaneous).
        wchar_t lay[32], fit[32];
        std::wstring ini2 = dir + L"\\party.ini";
        GetPrivateProfileStringW(L"simul", L"layout", L"grid", lay, 32, ini2.c_str());   // grid = side by side for 2
        GetPrivateProfileStringW(L"simul", L"fit", L"letterbox", fit, 32, ini2.c_str());
        simul::SetLayout(_wcsicmp(lay, L"stacked") == 0 ? 1 : _wcsicmp(lay, L"grid") == 0 ? 2 : 0,
                         _wcsicmp(fit, L"stretch") != 0);
        simul::SetArenaDiff(GetPrivateProfileIntW(L"simul", L"arenadiff", 0, ini2.c_str()) != 0);
        g_artLog = GetPrivateProfileIntW(L"debug", L"artlog", 0, ini2.c_str()) != 0;
        {   // [monitors] enabled = 0 turns "2 Monitors" off; layout = stacked puts 2 screen-2 matches above each other
            wchar_t ml[32];
            GetPrivateProfileStringW(L"monitors", L"layout", L"side", ml, 32, ini2.c_str());
            monitors::Configure(GetPrivateProfileIntW(L"monitors", L"enabled", 1, ini2.c_str()) != 0,
                                _wcsicmp(ml, L"stacked") == 0 ? 1 : 0);
        }
        // collapse = 1: a finished match's cell is dropped and the running matches get its room.
        simul::SetCollapse(GetPrivateProfileIntW(L"simul", L"collapse", 1, ini2.c_str()) != 0);
        // collapseDelay = seconds the results card counts down first; collapseAnim = views move smoothly.
        simul::SetCollapseDelay((int)GetPrivateProfileIntW(L"simul", L"collapseDelay", 10, ini2.c_str()));
        simul::SetCollapseAnim(GetPrivateProfileIntW(L"simul", L"collapseAnim", 1, ini2.c_str()) != 0);
        // [clash] facing = 0 right stick / 1 automatic / 2 both (Hero Clash turning for players).
        selgame::SetClashFacing((int)GetPrivateProfileIntW(L"clash", L"facing", selgame::kFaceBoth, ini2.c_str()));
        // [clash] fighters = 2..6 (Hero Clash, set on the controllers screen).
        selgame::SetClashFighters((int)GetPrivateProfileIntW(L"clash", L"fighters", 6, ini2.c_str()));
        selgame::SetBossChallengers((int)GetPrivateProfileIntW(L"clash", L"challengers", 5, ini2.c_str()));   // Boss Clash, as above
        selgame::LoadBossSet(ini2.c_str());
        // [gfx] shadows = 2 sprite shadows projected on the stage (default) / 1 flat sprite shadows / 0 the
        // game's round ones (shadow.cpp).
        shadow::SetLog(LogLine);
        shadow::SetStyle((int)GetPrivateProfileIntW(L"gfx", L"shadows", 2, ini2.c_str()));
        // [gfx] shadowFollow = 1 on river raft / glacier the sun turns with the stage (default) / 2 the same,
        // kept behind the fighters / 0 the fixed light.
        shadow::SetFollow((int)GetPrivateProfileIntW(L"gfx", L"shadowFollow", 1, ini2.c_str()));
        // [gfx] stageFx = 1 stage atmosphere (lava haze / glow / embers), stageLight = 1 the stage's light on
        // the fighters, stageFxAny = 1 the lava look on every stage (testing) (atmos.cpp).
        atmos::SetLog(LogLine);
        atmos::SetFx(GetPrivateProfileIntW(L"gfx", L"stageFx", 1, ini2.c_str()) != 0);
        atmos::SetLight(GetPrivateProfileIntW(L"gfx", L"stageLight", 1, ini2.c_str()) != 0);
        atmos::SetFxStrength((int)GetPrivateProfileIntW(L"gfx", L"stageFxStrength", 100, ini2.c_str()));
        // [gfx] moveLight = special-move light % (effects light the stage and the fighters; 0 = off)
        atmos::SetMoveLight((int)GetPrivateProfileIntW(L"gfx", L"moveLight", 100, ini2.c_str()));
        // [gfx] moveShadows = the secondary shadows the special-move lights cast: darkness %, 0 = off (shadow.cpp)
        shadow::SetMoveShadows((int)GetPrivateProfileIntW(L"gfx", L"moveShadows", 100, ini2.c_str()));
        // [debug] shadowCull = 0 turns the shadows' early culling off (A/B for the Deck speed work, 2026-12-19)
        shadow::SetCull(GetPrivateProfileIntW(L"debug", L"shadowCull", 1, ini2.c_str()) != 0);
        shadow::SetCullCheck(GetPrivateProfileIntW(L"debug", L"shadowCullCheck", 0, ini2.c_str()) != 0);
        shadow::SetOccMerge(GetPrivateProfileIntW(L"debug", L"shadowOccMerge", 1, ini2.c_str()) != 0);
        // [gfx] stageFill = Hero Clash stage fixes (bigger far backdrops, gap copies, background colours), 1 = on
        atmos::SetStageFill(GetPrivateProfileIntW(L"gfx", L"stageFill", 1, ini2.c_str()) != 0);
        atmos::SetMoveLog(GetPrivateProfileIntW(L"debug", L"moveLog", 0, ini2.c_str()) != 0);
        atmos::SetMoveTest(GetPrivateProfileIntW(L"debug", L"moveTest", 0, ini2.c_str()) != 0);
    atmos::SetSnowTest(GetPrivateProfileIntW(L"debug", L"snowTest", 0, ini2.c_str()) != 0);
        // [gfx] stageFxSpace = 0 smoke / embers follow the stage (default) / 1 fixed to the screen
        atmos::SetScreenSpace(GetPrivateProfileIntW(L"gfx", L"stageFxSpace", 0, ini2.c_str()) != 0);        atmos::SetLightStrength((int)GetPrivateProfileIntW(L"gfx", L"stageLightStrength", 100, ini2.c_str()));
        // stage lights on the fighters (stagelight.cpp): defaults + the editor's <game>\party_lights.json
        stagelight::SetLog(LogLine);
        stagelight::SetFile(dir + L"\\party_lights.json");
        // [gfx] shaders = 1 our pixel shader for the fighters (shaderfx.cpp)
        shaderfx::SetEnabled(GetPrivateProfileIntW(L"gfx", L"shaders", 1, ini2.c_str()) != 0);
        shaderfx::SetDebug((int)GetPrivateProfileIntW(L"gfx", L"shaderDebug", 0, ini2.c_str()));
        // [gfx] fighterLight = 0 rim glow / 1 normal maps / 2 normal maps + rim glow (default since 2026-11-25)
        shaderfx::SetLightMode((int)GetPrivateProfileIntW(L"gfx", L"fighterLight", 2, ini2.c_str()));
        shaderfx::SetNormalSmooth((int)GetPrivateProfileIntW(L"gfx", L"normalSmooth", 80, ini2.c_str()));
        // per-stage overrides of these ([stage00] .. [stage10], editor Game settings stage cards)
        stagecfg::SetLog(LogLine);
        stagecfg::Load(ini2);
        // [gfx] rimStyle = 1 bold (default) / 0 classic
        shaderfx::SetRimStyle((int)GetPrivateProfileIntW(L"gfx", L"rimStyle", 1, ini2.c_str()));
        // [gfx] hyperBg / hyperBgClash = hyper background: 0 game blue, 1 player colour, 2 none (hyperbg.h)
        hyperbg::SetLog(LogLine);
        hyperbg::SetColorFn(&HyperRecColor);
        hyperbg::SetMode((int)GetPrivateProfileIntW(L"gfx", L"hyperBg", 1, ini2.c_str()));
        hyperbg::SetClashMode((int)GetPrivateProfileIntW(L"gfx", L"hyperBgClash", 2, ini2.c_str()));   // (default No effect, TheSplitScreenGuy 2026-12-17)
        hyperbg::SetParts((int)GetPrivateProfileIntW(L"gfx", L"hyperParts", hyperbg::kAllParts, ini2.c_str()));
        hyperbg::SetClashParts((int)GetPrivateProfileIntW(L"gfx", L"hyperPartsClash", hyperbg::kAllParts, ini2.c_str()));
        hyperbg::SetTeamMode((int)GetPrivateProfileIntW(L"gfx", L"hyperBgTeam", 2, ini2.c_str()));   // Team Play / Arcade Team Brawl
        hyperbg::SetSoloMode((int)GetPrivateProfileIntW(L"gfx", L"hyperBgSolo", 0, ini2.c_str()));   // one person playing: the original blue
        hyperbg::SetTeamParts((int)GetPrivateProfileIntW(L"gfx", L"hyperPartsTeam", hyperbg::kAllParts, ini2.c_str()));
        // custom stages (customstage.h)
        customstage::SetLog(LogLine);
        customstage::SetDir(dir);

        atmos::SetAnyStage(GetPrivateProfileIntW(L"gfx", L"stageFxAny", 0, ini2.c_str()) != 0);
    }
    editsrv::Start(dir + L"\\party_editor", dir + L"\\party_palettes", LogLine);
    g_cursorColors = GetPrivateProfileIntW(L"general", L"cursorColors", 1, ini.c_str()) != 0;
    // Optional colour overrides: [colors] p3=R,G,B ... p6=R,G,B
    for (int p = 3; p <= 6; p++) {
        wchar_t key[8], buf[64];
        swprintf_s(key, L"p%d", p);
        GetPrivateProfileStringW(L"colors", key, L"", buf, 64, ini.c_str());
        int r, g, b;
        if (buf[0] && swscanf_s(buf, L"%d,%d,%d", &r, &g, &b) == 3)
            cursor::SetColor(p - 1, (uint8_t)r, (uint8_t)g, (uint8_t)b);
    }
    Log("config: %ls\\party.ini, mode=%s, cursorColors=%d", dir.c_str(), ModeName(g_mode), g_cursorColors ? 1 : 0);
    if (input::Start(g_self, cfg, LogLine)) InterlockedExchange(&g_inputReady, 1);
}

// Players on each side: side 0 (P1) = players 0,2,4 for pick slots 0,1,2; side 1 (P2) = 1,3,5.
int TeamPlayer(int side, int slot) { return side + slot * 2; }

struct Team {
    bool    valid = false;
    int     pointSlot = -1;     // pick slot of the current point character
    int     order[3] = {-1, -1, -1};  // live team order of the character picked in slot k
};

// Reads one side's team from the team table. Entry 0 is the point character.
Team ReadTeam(int side) {
    Team t;
    __try {
        uintptr_t tbl = Read<uintptr_t>(game::kTeamTablePtr);
        if (!tbl) return t;
        int seen = 0;
        for (int k = 0; k < 3; k++) {
            uint8_t* c = Read<uint8_t*>(tbl + game::kTeamFirst + side * game::kSideStride + k * 8);
            if (!c) return t;
            int slot = c[game::kCharPickSlot];
            if (slot < 0 || slot > 2) return t;
            t.order[slot] = c[game::kCharOrder];
            seen |= 1 << slot;
            if (k == 0) t.pointSlot = slot;
        }
        t.valid = (seen == 7);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        t.valid = false;
    }
    return t;
}

// A match is running: BOTH teams' tables are valid with a point character. (One team's table becomes
// valid as soon as its three picks are in, while the other team may still be selecting.)
bool ArcadeOn(); bool ArcadeSelectNow(); bool ArcadeLoadNow();   // (Party Edition Arcade, below)
bool InMatch() {
    // Party Edition Arcade (TheSplitScreenGuy 2026-12-19): after a loss, Continue goes back to the character select (02-01-01) with
    // the lost match's teams still in the tables, so this read "a match" and the party select never started (the
    // game's own select showed). The arcade's select mode is never a match.
    if (ArcadeOn() && ArcadeSelectNow()) return false;
    // The same for the first step after that select (02-01-02-00, the match being loaded): the lost match's teams are still
    // there for one frame. Team Brawl brought its heroes in on that frame, so the real fight was a plain 1 vs 3
    // (TheSplitScreenGuy 2026-12-26: lost, pressed Start to continue, picked a new hero).
    if (ArcadeOn() && ArcadeLoadNow()) return false;
    for (int s = 0; s < 2; s++) {
        Team t = ReadTeam(s);
        if (!t.valid || t.pointSlot < 0 || t.order[t.pointSlot] != 0) return false;
    }
    return true;
}

// Character select: picks completed on this side (0..3), or -1 if unreadable.
int PickCount(int side) {
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return -1;
        int v = Read<uint8_t>(st + game::kPickCount + side * game::kSideBlockStride);
        return v <= 3 ? v : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// The player who should act for pick slot `slot` on `side`: its owner, or (if they have no
// controller) the first connected teammate in pick order. -1 if nobody on the side is connected.
int ActingPlayer(int side, int slot) {
    int owner = TeamPlayer(side, slot);
    if (input::Connected(owner)) return owner;
    for (int s = 0; s < 3; s++)
        if (input::Connected(TeamPlayer(side, s))) return TeamPlayer(side, s);
    return -1;
}

// Hyper background tint (hyperbg): the colour of whoever did the hyper. Hero Clash: every seat is its own
// player (bots included). Team games: the player steering that fighter (a teammate for an absent owner);
// a CPU team (nobody connected): the seat's own colour.
uint32_t HyperRecColor(int rec) {
    if (rec < 0 || rec > 5) return 0x0000FF;
    int side = rec & 1, slot = rec >> 1;
    int p = selgame::HeroClash() ? rec : ActingPlayer(side, slot);
    if (p < 0) p = rec;
    return cursor::ColorArgb(p) & 0xFFFFFF;
}

// Versus sub-modes with fewer than 3 fighters per team: the filler picks (pick slots >= team size) are
// kept at 0 health for the whole match, so the game treats them as already KO'd: no HUD bar, no tag, no
// assist, and the team loses when its real fighters are down. Called before and after the MvC2 step so a
// round start that refills health never shows for a frame.
bool g_fillersLogged = false;
// Versus Settings "Timer: Infinite" (TheSplitScreenGuy 2026-12-30): the round timer (S+0x32540, 99 down) is put back to 99 before and after every
// step; its fraction (+1) keeps running, so stage triggers that watch it still start.
void HoldTimer() {
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        uint8_t* t = reinterpret_cast<uint8_t*>(st + 0x32540);
        if (*t > 0 && *t < 99) *t = 99;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
void KillFillers() {
    if (g_mode != Mode::Party || Online() || !InMatch()) { g_fillersLogged = false; return; }
    if (selgame::InfiniteTimer()) HoldTimer();
    if (vsel::TeamSize(0) >= 3 && vsel::TeamSize(1) >= 3) return;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        for (int side = 0; side < 2; side++)
            for (int k = vsel::TeamSize(side); k < 3; k++) {
                uintptr_t rec = st + game::kCharRecBase + (side + k * 2) * game::kSideBlockStride;
                *reinterpret_cast<uint16_t*>(rec + game::kCharHealth) = 0;
                *reinterpret_cast<uint16_t*>(rec + game::kCharRedHealth) = 0;
                // Arcade: after Abyss the whole team walks in for a victory pose, KO'd heroes too: the fillers stay unseen
                // (+0x170 = drawn; user 2026-12-26: Cable posed between Ryu and Zangief).
                if (side == 0 && ArcadeOn()) *reinterpret_cast<uint8_t*>(rec + 0x170) = 0;
            }
        if (!g_fillersLogged) {
            g_fillersLogged = true;
            Log("match: %d vs %d, filler picks KO'd", vsel::TeamSize(0), vsel::TeamSize(1));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool SideHasPlayers(int side) {
    for (int k = 0; k < 3; k++) if (input::Connected(TeamPlayer(side, k))) return true;
    return false;
}

// Versus Settings "Match Type" of the current match (Party Edition Versus launches); -1 = none chosen
// (Arcade / Training / older behaviour): teammates call their assist and the point player can too.
enum { kMatchLegacy = -1, kMatchClassic = 0, kMatchPlayerAssists = 1, kMatchSimultaneous = 2 };
// Simultaneous Single Hero follow-up match (survivors of the cells, one team match): set up by
// StartFollowUp, over when that match is left. Played with Player Assists rules.
bool g_followUp = false;
bool g_fuSeenMatch = false;
int g_fuHealth[2][3] = {};     // carried health per side / pick slot
int g_fuRed[2][3] = {};        // ... and red (recoverable) health
uint64_t g_fuMatchFrame = 0;   // frames since the follow-up fight started
int g_fuChar[2] = {};          // point character per side (preset slot 1)
int CurrentMatchType() {
    if (g_followUp) return kMatchPlayerAssists;
    if (selgame::ArcadeLaunch()) return selgame::MatchType();   // Arcade Settings' Assist Calls (0 / 1)
    return selgame::VersusMode() >= 0 ? selgame::MatchType() : kMatchLegacy;
}

uint32_t g_prevPad[6] = {};   // players' words last frame (assist button edges)

// Player Assists: a teammate's LK / HK / HP (A / B / Y on the default pad layout) calls their character's assist as
// The game reads the assist type (record +0x655) when the assist starts (verified: B.B. Hood 0/1/2 ->
// animations 00/04/05 of group 0x15), so the type is written on the press, then the A1/A2 bit for the
// character's team order is sent like any assist call.
void SetAssistType(int side, int slot, int type) {
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (st) *reinterpret_cast<uint8_t*>(st + game::kCharRecBase + (side + slot * 2) * game::kSideBlockStride +
                                            game::kRecAssistType) = static_cast<uint8_t>(type);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool ArcadeOn();       // Party Edition Arcade (below, "Party Edition Arcade")
bool ArcadePulse();    // ... its Start pulse after the launch
bool ArcadeSelectNow();   // ... its character select is on screen
namespace clash { bool OwnInput(); }   // the heroes get their own words (HeroInput)
// One-button Special / Hyper (e178): the word of player p steering side `side`'s hero of pick slot `slot`.
uint32_t OneButtonWord(int p, int side, int slot, uint32_t w) {
    const int real = input::RealPlayer(p);
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st || slot < 0) return w;
        return onebtn::Filter(real, st + game::kCharRecBase + (side + slot * 2) * game::kSideBlockStride, w, input::OneButton(p), g_frame);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return w;
    }
}
// Party routing for one side. Returns false to leave the game's own input in place.
bool PartyWord(int side, uint32_t* out) {
    const bool arcade = ArcadeOn();
    // Party Edition Arcade: Team 2 is the arcade's CPU team - no input at all, so no pad joins as a challenger.
    if (arcade && side == 1) { *out = 0; return true; }
    if (vsel::SpeedMenuWord(side, out)) return true;   // "Free Select" speed: the select waits for this team's answer
    // A team with nobody connected keeps the game's own input, unless the party select is running it for
    // a player from the other team (single player: they pick both teams).
    if (!SideHasPlayers(side) && !vsel::Managed(side)) {
        // Party Versus / Training launched through the Controllers screen with this team left empty:
        // the team is the CPU's. Block the game's own input for it (a second pad would otherwise reach it
        // as the collection's "guest" and take the side over), so MvC2 runs it as the CPU, like vanilla
        // Versus with one player. Other launches (Arcade, F1 Training) keep the game's own input.
        if (selgame::VersusMode() >= 0) { *out = 0; return true; }
        return false;
    }
    Team t = ReadTeam(side);
    bool fight = t.valid && t.order[t.pointSlot] == 0 && InMatch();
    uint32_t w = 0;
    if (fight) {
        // Owner = whoever picked the point character; if they have no controller, the first teammate
        // (in pick order) who does. That way a lobby with fewer than 6 players still works.
        int owner = ActingPlayer(side, t.pointSlot);
        w = input::Word(owner);
        if (!clash::OwnInput()) w = OneButtonWord(owner, side, t.pointSlot, w);
        int mt = CurrentMatchType();
        // Classic: teammates wait to be tagged in; only the on-screen player acts (assists + tags).
        // Player Assists: teammates with a controller call their own (the on-screen player calls the rest, below) with LK / HK /
        // HP = alpha / beta / gamma (A1 / A2 = their current type).
        // Legacy (no Versus Settings): teammates call their assist with A1, A2 or a tag combo, and the
        // on-screen player can call assists too. In every mode only the on-screen player's tag combos swap.
        if (mt == kMatchPlayerAssists) {
            // Only a teammate with a controller calls their own assist; a slot without one, or the on-screen
            // player's own hero while they stand in for somebody (fewer players than heroes), stays on the
            // on-screen player's A1 / A2 (TheSplitScreenGuy: Arcade 2026-12-19, Versus 2026-12-23).
            const uint32_t down = w & ~g_prevPad[owner];
            for (int slot = 0; slot < 3; slot++) {
                if (slot == t.pointSlot) continue;
                const int pl = TeamPlayer(side, slot);
                const uint32_t assist = (t.order[slot] == 1) ? game::kA1 : game::kA2;
                if (pl != owner && input::Connected(pl)) w &= ~assist;
                else if (down & assist) selui::SetAssistCaller(side, owner);   // (the arrow: not the last teammate's)
            }
        } else selui::SetAssistCaller(side, -1);
        for (int slot = 0; slot < 3 && mt != kMatchClassic; slot++) {
            if (slot == t.pointSlot || TeamPlayer(side, slot) == owner) continue;
            int pl = TeamPlayer(side, slot);
            if (!input::Connected(pl)) continue;   // (that slot's assist is the on-screen player's)
            uint32_t pw = input::Word(pl);
            uint32_t assist = (t.order[slot] == 1) ? game::kA1 : game::kA2;
            if (mt == kMatchPlayerAssists) {
                uint32_t down = pw & ~g_prevPad[pl];
                int type = (down & game::kLK) ? 0 : (down & game::kHK) ? 1 : (down & game::kHP) ? 2 : -1;
                if (type >= 0) {
                    SetAssistType(side, slot, type);
                    static const char* kNames[] = {"alpha", "beta", "gamma"};
                    Log("match: player %d calls slot %d as %s", pl + 1, slot + 1, kNames[type]);
                }
                // The arrow over the incoming assist shows this player ("3P".."6P" in their colour).
                if (down & (game::kLK | game::kHK | game::kHP | game::kA1 | game::kA2)) selui::SetAssistCaller(side, pl);
                if (pw & (game::kLK | game::kHK | game::kHP | game::kA1 | game::kA2)) w |= assist;
                continue;
            }
            bool tagCombo = (pw & (game::kLP | game::kLK)) == (game::kLP | game::kLK) ||
                            (pw & (game::kHP | game::kHK)) == (game::kHP | game::kHK);
            if ((pw & (game::kA1 | game::kA2)) || tagCombo) w |= assist;
        }
    } else {
        int picks = PickCount(side);
        uint32_t vw;
        if (picks >= 0 && picks <= 2 && vsel::SideWord(side, picks, &vw)) {
            // Simultaneous select: slots 1/2 are fed from the owner's locked virtual pick (or wait).
            w = vw;
        } else if (picks >= 0 && picks <= 2) {
            // Character select: pick k (character + assist type) belongs to that pick's player.
            w = input::Word(ActingPlayer(side, picks));
        } else {
            // Other screens: the whole team shares control.
            for (int slot = 0; slot < 3; slot++) w |= input::Word(TeamPlayer(side, slot));
        }
        // Arcade: Team 1's Start works outside the character select (title, continue), plus the pulse after the
        // launch; the keyboard's Start (stripped from its word) too.
        bool start = false;
        if (arcade && side == 0 && !ArcadeSelectNow()) {
            for (int slot = 0; slot < 3; slot++) start |= input::StartPressed(TeamPlayer(side, slot)) || (input::Word(TeamPlayer(side, slot)) & 0x0008u);
            start |= ArcadePulse();
        }
        w &= ~0x0008u;   // Start only counts in a match (taunt); the collection doesn't pass it on menus either
        if (start) w |= 0x0008u;
    }
    // Hero Clash / Team Play: no assist buttons before the fight (2026-12-26). MvC2 reads one held while the match loads
    // as "start with that hero"; the point was then not record 0 / 1, IntroStart never saw the round start and the
    // six heroes came in up to 18 s late. (Team matches keep that MvC2 feature.)
    if (selgame::HeroClash() && InMatch()) {
        __try {
            uintptr_t st = Read<uintptr_t>(game::kStatePtr);
            if (st && Read<uint8_t>(st + 0x324E0) < 4) w &= ~static_cast<uint32_t>(game::kA1 | game::kA2);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    // (the attract demo's fights count as a match above: the launch pulse still goes through)
    if (arcade && side == 0 && ArcadePulse()) w |= 0x0008u;
    *out = w;
    return true;
}

// F10: dump every existing texture in ids 0x800..0x8FF to logs\tex\tex_XXX.bmp (for UI work).
bool g_f10Down = false;
void DumpTextures() {
    std::wstring dir = partylog::Path(L"tex");
    CreateDirectoryW(dir.c_str(), nullptr);
    int saved = 0, skipped = 0;
    for (uint32_t id = 0x800; id < 0xD00; id++) {
        if (id == 0x900) id = 0xC00;   // select-screen textures 0x8xx, match HUD / system textures 0xCxx
        void* t = gfx::EngineTexture(id);
        if (!t) continue;
        gfx::Image img;
        if (!gfx::Read(t, &img)) {
            if (skipped++ < 12) Log("F10: tex 0x%03X skipped (DXGI format %d)", id, gfx::LastFormat());
            continue;
        }
        wchar_t name[64];
        swprintf_s(name, L"\\tex_%03X_%ux%u.bmp", id, img.width, img.height);
        if (gfx::SaveBmp(dir + name, img)) saved++;
    }
    Log("F10 texture dump: %d saved, %d skipped (not RGBA8 or unreadable) -> logs\\tex", saved, skipped);
}

// Character-select cursor colours (after the step, so newly created select textures exist).
void UpdateCursorColors() {
    if (!g_cursorColors) return;
    bool inSelect = false;
    int actor[2] = {-1, -1};
    if (g_mode == Mode::Party && !Online()) {
        int c0 = PickCount(0), c1 = PickCount(1);
        bool fight = InMatch();
        inSelect = !fight && c0 >= 0 && c1 >= 0;
        if (inSelect) {
            actor[0] = ActingPlayer(0, c0 > 2 ? 2 : c0);
            actor[1] = ActingPlayer(1, c1 > 2 ? 2 : c1);
        }
    }
    cursor::Update(inSelect, actor[0], actor[1], LogLine);
}

// ---- Simultaneous select split -------------------------------------------------------------------
// Match k is the pair of players 2k+1 / 2k+2: with the input remap they are players 1 / 2 to every
// module, each owning its whole side (vsel's "teammate without pad" logic lets one player pick all).
void SelectContext(int k) {
    if (k < 0) {
        input::SetRemap(nullptr);
        vsel::SetInstance(0); cursor::SetInstance(0); selui::SetInstance(0); skins::SetInstance(0);
        return;
    }
    int map[6] = {simul::CellPlayer(k, 0), simul::CellPlayer(k, 1), -1, -1, -1, -1};   // (2k, 2k + 1; a tournament's later rounds: its pairs)
    input::SetRemap(map);
    vsel::SetInstance(k); cursor::SetInstance(k); selui::SetInstance(k); skins::SetInstance(k);
}

// Per-skin select portraits (artrep "card"): while a team is in its colour step (or entering its last
// pick), re-upload the side banners from their staging whenever the picks' skins change, so the texture
// fill patches the skin's strip in (the game itself only re-uploads them when a pick is entered).
void HookTexFill(uintptr_t app, uint32_t id, uint32_t w, uint32_t h, uint32_t fmt, const uint8_t* src);
std::string g_bannerSig[3];
void ReuploadBanners() {
    __try {
        uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
        uintptr_t gfx = *reinterpret_cast<uintptr_t*>(0x142EF0AB0);
        uint8_t* ram = gfx ? *reinterpret_cast<uint8_t**>(gfx + 8) : nullptr;
        if (!app || !ram) return;
        for (int side = 0; side < 2; side++)
            HookTexFill(app, 0x810 + side, 256, 256, 0x101, ram + 0xDB0000 + side * 0x20000);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
void RefreshBanners(int cell) {
    if (cell < 0 || cell > 2) return;
    vsel::Phase p0 = vsel::TeamPhase(0), p1 = vsel::TeamPhase(1);
    auto colour = [](vsel::Phase p) { return p == vsel::Phase::Colors || p == vsel::Phase::Commit; };
    if (InMatch() || !(colour(p0) || colour(p1))) { g_bannerSig[cell].clear(); return; }
    std::string sig = artrep::BannerSignature();
    if (sig == g_bannerSig[cell]) return;
    bool first = g_bannerSig[cell].empty();
    g_bannerSig[cell] = sig;
    if (first && sig.find('+') == std::string::npos) return;   // nothing to show yet
    ReuploadBanners();
}

extern volatile long g_rematchCover;
extern bool g_coverPick;
// One match's whole step in the select split: its party select, routing, the MvC2 step, cursor colours.
void SplitStep(int k) {
    SelectContext(k);
    if (g_rematchCover && g_coverPick && vsel::InSelect()) return;   // nobody picks behind the ROUND card
    uint32_t* cur = reinterpret_cast<uint32_t*>(Machine() + game::kMachCur);
    vsel::SetPartyActive(true);
    // All-CPU Simultaneous: the director pad is player 1 only while this cell is not fighting (its select).
    input::SetDirectorLive(!InMatch());
    bool sel = !InMatch() && PickCount(0) >= 0 && PickCount(1) >= 0;
    vsel::Update(sel, LogLine);
    uint32_t w;
    cur[0] = PartyWord(0, &w) ? w : 0;
    cur[1] = PartyWord(1, &w) ? w : 0;
    KillFillers();
    g_origStep();
    KillFillers();
    UpdateCursorColors();
    RefreshBanners(k);
}

// Rematch "Yes - same characters" (Versus results, selgame): MvC2 restarts into its select as for any
// rematch; the select is preset with every slot's last character + colour (vsel::LastPick, owner = side +
// 2 x slot; team sizes as the Versus Settings), so the feeder enters them by itself, and a card covers the
// select screen until the match loads (g_rematchCover). Preset selects use Player Assists rules (default
// assist types). Without a complete last pick it is a normal rematch. Simultaneous (2026-12-26): every cell replays its
// own picks (vsel::ReplaySplit) once the select has split; assist types and game speed come with them.
volatile long g_rematchCover = 0;
DWORD g_rematchCoverSince = 0;
float g_rematchHue = 0.6f;   // rematch card bar colour (random per rematch)
// Assist types (record +0x655, read when an assist starts) of the last match, kept for a same-characters
// rematch: a preset select enters default types, so they are written back on the rematch's records from its
// load until its fight starts (team phase S+0x324E0 reaches 4). (A full state-block snapshot can't do this:
// the rematch reboots MvC2 and its memory lands at a new address.)
uint8_t g_assistSaved[6] = {};
int g_speedSaved = -1;   // game speed (mode +0x89) of the last fight, for a same-characters rematch
bool g_assistValid = false;
volatile long g_assistRestore = 0;
void AssistMemory() {
    static bool wasMatch = false;
    static bool recorded = false;
    bool m = InMatch();
    if (!m) { wasMatch = false; recorded = false; return; }
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        int ph = Read<uint8_t>(st + 0x324E0);
        if (g_assistRestore) {
            for (int i = 0; i < 6; i++)
                *reinterpret_cast<uint8_t*>(st + game::kCharRecBase + i * game::kSideBlockStride + game::kRecAssistType) = g_assistSaved[i];
            if (ph >= 4) {
                InterlockedExchange(&g_assistRestore, 0);
                recorded = true;   // this match's types are the restored ones
                Log("rematch: assist types restored (%d %d %d / %d %d %d)", g_assistSaved[0], g_assistSaved[2], g_assistSaved[4],
                    g_assistSaved[1], g_assistSaved[3], g_assistSaved[5]);
            }
        } else if (!recorded && ph >= 4) {   // the fight started: remember this match's types
            for (int i = 0; i < 6; i++)
                g_assistSaved[i] = Read<uint8_t>(st + game::kCharRecBase + i * game::kSideBlockStride + game::kRecAssistType);
            if (uint8_t* mb = Read<uint8_t*>(game::kModePtr)) g_speedSaved = mb[0x89];
            g_assistValid = true;
            recorded = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    wasMatch = m;
}
// A game launched from the settings (or MvC2 started again) that the step hasn't handled yet: what the last game showed must not be
// drawn any more (2026-12-29: a quit tournament's panels flashed up before the next game's select).
long g_seenLaunch = -1;
bool LaunchPending() { return g_seenLaunch >= 0 && selgame::Launches() != g_seenLaunch; }
const char* g_coverTitle = "REMATCH";
const char* g_coverSub = "SAME FIGHTERS - GET READY!";
bool g_coverPick = false;   // the card before a select of its own (Round Robin, New Each Round); a rematch enters the kept picks behind its card
void RematchSameCharacters() {
    auto cover = [] {
        g_coverTitle = "REMATCH"; g_coverSub = "SAME FIGHTERS - GET READY!"; g_coverPick = false;
        g_rematchCoverSince = GetTickCount();
        // A new bar colour every rematch (TheSplitScreenGuy 2026-11-24): any hue, fairly saturated.
        g_rematchHue = float((GetTickCount() * 2654435761u) >> 16 & 0xFFFF) / 65536.f;
        InterlockedExchange(&g_rematchCover, 1);
    };
    if (selgame::MatchType() == kMatchSimultaneous) {
        const int mode = selgame::VersusMode();
        const int cells = (std::min)(selgame::VersusSize(mode, 0), selgame::VersusSize(mode, 1));
        static const int kRound1[3][2] = {{0, 1}, {2, 3}, {4, 5}};
        // (a tournament starts again from round 1: its last split was only the final)
        if (selgame::Tournament() ? !vsel::ReplayPairs(3, kRound1) : !vsel::ReplaySplit(cells, selgame::Fighters() + 1)) { Log("rematch: Simultaneous: not every match's picks known -> normal select"); return; }
        cover();
        Log("rematch: same characters (Simultaneous, %d matches replayed)", cells);
        return;
    }
    int size[2];
    vsel::PresetPick picks[2][3] = {};
    for (int s = 0; s < 2; s++) {
        size[s] = selgame::TeamPicks(selgame::VersusMode(), s);
        for (int k = 0; k < size[s]; k++) {
            int ch = -1, col = 0;
            if (!vsel::LastPick(s + 2 * k, &ch, &col) || ch < 0) {
                Log("rematch: no last pick for side %d slot %d -> normal select", s + 1, k + 1);
                return;
            }
            picks[s][k] = vsel::PresetPick{ch, col};
        }
    }
    vsel::SetPreset(size, picks);
    vsel::SetPresetSkip(true);   // straight past the select screen (vsel TrySkipSelect)
    vsel::SetPresetSpeed(g_speedSaved);   // and the same game speed
    if (g_assistValid) InterlockedExchange(&g_assistRestore, 1);
    cover();
    Log("rematch: same characters (%d vs %d picks preset)", size[0], size[1]);
}
// HSV (h 0..1) -> opaque ARGB.
uint32_t HsvArgb(float h, float s, float v) {
    h = (h - floorf(h)) * 6.f;
    int i = static_cast<int>(h);
    float f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    float r, g, b;
    switch (i % 6) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
    }
    auto c = [](float x) { return uint32_t(x < 0 ? 0 : x > 1 ? 255 : x * 255.f + 0.5f); };
    return 0xFF000000u | (c(r) << 16) | (c(g) << 8) | c(b);
}
// Rematch card (same characters; TheSplitScreenGuy 2026-11-24 upgrade): a bar in a random colour with highlights (gloss
// band, bright edge lines, slanted stripes scrolling along it, a shine sweeping across every ~2 s) and the
// "REMATCH" title flying through it: in from off-screen left fast, easing into the middle, creeping on
// slowly while the game reboots / loads, then - once the match is ready - accelerating out to the right
// (kRematchExitMs) before the cover lifts for the VERSUS screen.
constexpr DWORD kRematchInMs = 450, kRematchExitMs = 350;
void DrawRematchCover() {
    if (!g_rematchCover) return;
    if (LaunchPending()) { InterlockedExchange(&g_rematchCover, 0); menuovl::Hide(); return; }   // (quit while it was up)
    // Until the preset select has run and the match is in (right after the reboot the team tables can still
    // look valid, so InMatch alone ends it at once).
    static bool sawSelect = false;
    static DWORD exitAt = 0;
    const DWORD now = GetTickCount();
    if (now - g_rematchCoverSince < 100) { sawSelect = false; exitAt = 0; }
    const bool inSelect = vsel::AnyInSelect();   // (Simultaneous: until every cell is past its select)
    if (inSelect) sawSelect = true;
    const bool repick = g_coverPick && simul::Active() && now - g_rematchCoverSince > 3500;   // the card, then the select
    if (!exitAt && (repick || (sawSelect && !inSelect && InMatch()) || now - g_rematchCoverSince > 30000))
        exitAt = now;   // the match is ready: the title leaves first
    if (exitAt && now - exitAt >= kRematchExitMs) {
        sawSelect = false;
        exitAt = 0;
        InterlockedExchange(&g_rematchCover, 0);
        menuovl::Hide();   // the published overlay frame stays until cleared
        return;
    }
    // Look (TheSplitScreenGuy 2026-12-26: "slightly redesign our rematch screen to use that font as well"): the winner screen's - its dark
    // violet, pixel blocks along the bar, "REMATCH" as "nP WINS", the line below in the results table's font.
    // 2026-12-29 ("boost the visuals of the rematch art, because that's the same as the semi-final art"): drawn in tourney.cpp
    // now, with the tournament's cards. A tournament's next round gets its SEMIFINALS / FINALS card (both players, "VS");
    // everything else the REMATCH card in this rematch's random colour. The parts fly in during kRematchInMs and out
    // during kRematchExitMs, as the title did.
    const float t = float(now - g_rematchCoverSince) / 1000.f;
    const float in = (std::min)(1.f, float(now - g_rematchCoverSince) / kRematchInMs);
    const float out = exitAt ? (std::min)(1.f, float(now - exitAt) / kRematchExitMs) : 0.f;
    menuovl::Begin();
    if (!(tourney::On() && g_coverTitle == tourney::CoverTitle() && tourney::DrawCover(t, in, out)))
        tourney::DrawRematchCard(g_coverTitle, g_coverSub, g_rematchHue, t, in, out);
    menuovl::End();
}

// Song banner (TheSplitScreenGuy 2026-12-17, as fighting games like BlazBlue do): when a fight's song starts (music::NowSerial;
// also each Danger Room song change) a "NOW PLAYING" panel slides in from the left under the health bars, holds
// ~4 s with a little equalizer, then slides back out. Timed in MvC2 steps (pausing holds it; the overlay frame
// itself goes stale and hides while paused). Setting: [music] songBanner (editor Game settings).
// Ratio: a small "HEALTH x3" tag in the free row under the smaller team's life bars, while the fight runs.
bool RatioTagNow() {
    if (g_mode != Mode::Party || Online() || g_sessionVanilla || !selgame::RatioMatch() || selgame::HeroClash() || !InMatch()) return false;   // (Team Play: on the cards)
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        return st && Read<uint8_t>(st + 0x324E0) == 4;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void RatioTag() {
    for (int s = 0; s < 2; s++) {
        int num, den;
        if (!selgame::HealthRatio(s, &num, &den)) continue;
        const char* t = num % den ? "HEALTH x1.5" : num / den == 3 ? "HEALTH x3" : "HEALTH x2";
        const float size = 36.f, w = menuovl::FontWidth(t, size) + 40.f, h = 46.f;
        const float y = 138.f + (selgame::RatioSize(s) - 1) * 50.f, x = s ? 1920.f - 66.f - w : 66.f, sl = s ? -12.f : 12.f;
        const float body[8] = {x + sl, y, x + w + sl, y, x + w, y + h, x, y + h};
        menuovl::Quad(body, 0xD0101420);
        const float line[8] = {x + 3.f * sl / h, y + h - 3, x + w + 3.f * sl / h, y + h - 3, x + w, y + h, x, y + h};
        menuovl::Quad(line, 0xFFFFC040);
        menuovl::FontText(x + 20.f + sl / 2, y + 3, t, size, 0xFFFFE090, 0, true);
    }
}
// Knockout tournament (tourney.h): its graphics during the fights. Round 1: panels in the two free bottom corners; the
// full screen fights: tags under the life bars. Not on the cards between rounds or the select of a later round.
int TourneyInfoNow() {   // 0 nothing, 1 panels, 2 tags, 3 the bracket (every match of the round is over)
    // e180n: the champion's card stays up until the game's winner screen has started (about a second; the finished fight showed).
    if (tourney::On() && g_mode == Mode::Party && !Online() && !LaunchPending() && !g_gameRestarted && simul::EndedByGameOver() && tourney::CardOn() &&
        tourney::Champion(nullptr) >= 0 && tourney::CardTime() < 17.f && InMatch() && !selui::WinnerScreenSeen()) return 3;
    if (!tourney::On() || !simul::SelectSplit() || g_mode != Mode::Party || Online() || LaunchPending() || g_gameRestarted) return 0;
    bool running = false;
    int hp[2], w;
    for (int k = 0; simul::CellState(k, hp, &w); k++) running |= !simul::CellDone(k);
    if (!running || tourney::CardOn()) return tourney::CardOn() ? 3 : 0;
    if (tourney::OneAtATime()) return simul::CellFighting(tourney::CurrentCell()) && !vsel::AnyInSelect() ? 2 : 0;
    if (tourney::Cells() > 1) return 1;
    return simul::CellFighting(0) ? 2 : 0;
}
void TourneyInfo(int what) {
    if (what == 2) { tourney::DrawTags(); return; }
    if (what == 3) { tourney::DrawBracket(); return; }
    int hp[3][2] = {}, w[3] = {-1, -1, -1};
    bool fighting = false;
    for (int k = 0; k < 3; k++) { if (!simul::CellState(k, hp[k], &w[k])) break; fighting |= simul::CellFighting(k) || simul::CellDone(k); }
    tourney::DrawPanels(hp, w, fighting);
}
// The first card of a tournament: everybody's picks and portraits are kept for the later rounds.
void TourneyKeep() {
    if (!tourney::TakeFirst()) return;
    if (!tourney::Robin() || robin::Get().doneFights == 0) vsel::KeepRound();
    for (int h = 0; h < 3; h++) for (int p = 0; p < 6; p++) tourney::SetPortrait(tourney::Player(p / 2, p % 2), h, simul::CellArt(p / 2, p % 2, h));   // the cards' portraits
}
void TourneyStandings() {   // round robin: the table in the log
    if (!tourney::Robin()) return;
    char b[160]; int n = 0;
    for (const auto& r : robin::Get().now) n += _snprintf_s(b + n, sizeof(b) - size_t(n), _TRUNCATE, " %dP %d (%d%%)", r.player + 1, r.wins, r.health);
    Log("tournament: standings after %d fights:%s", robin::Get().doneFights, b);
}
// simul, One at a Time: a fight that isn't the round's last one is over.
void TourneyFightOver(int cell, int winner, int health, int steps) {
    TourneyKeep();
    Log("tournament: match %d: winner side %d, health %d, %d steps", cell + 1, winner + 1, health, steps);
    tourney::FightOver(cell, winner, health, steps);
    const int c = tourney::CurrentCell();
    Log("tournament: next fight: match %d, %dP vs %dP", c + 1, tourney::Player(c, 0) + 1, tourney::Player(c, 1) + 1);
    TourneyStandings();
}
// simul: every match of this round is over / the select is back for the next one.
bool TourneyRoundOver(const int* winner, const int* health, const int* endedAt, int cells) {
    TourneyKeep();
    const bool more = tourney::RoundOver(winner, health, endedAt, cells);
    for (int k = 0; k < cells; k++) Log("tournament: match %d: winner side %d, health %d", k + 1, winner[k] + 1, health[k]);
    if (tourney::LosersWinner() >= 0) Log("tournament: losers bracket won by %dP", tourney::LosersWinner() + 1);
    if (more) for (int k = 0; k < tourney::Cells(); k++) Log("tournament: next (stage %d): %dP vs %dP", tourney::Stage(), tourney::Player(k, 0) + 1, tourney::Player(k, 1) + 1);
    else Log("tournament: champion %dP", tourney::Champion(nullptr) + 1);
    TourneyStandings();
    return more;
}
void TourneyRoundGo() {
    int pl[3][2] = {};
    for (int k = 0; k < tourney::Cells() && k < 3; k++) for (int s = 0; s < 2; s++) pl[k][s] = tourney::Player(k, s);
    if (tourney::Repick()) vsel::ReplayNone();   // round robin, New Each Round: a select of its own
    else if (!vsel::ReplayPairs(tourney::Cells(), pl)) { Log("tournament: round 1 picks missing -> stopped"); tourney::Stop(); return; }
    tourney::WantNext();
    // The select that comes back starts unsplit, as after a new launch: without this it would enter the kept picks itself,
    // before the split gives them to its cells (seen: the final with the game's default heroes, never split).
    for (int k = 0; k < vsel::kInstances; k++) { vsel::SetInstance(k); vsel::Update(false, LogLine); }
    SelectContext(-1);
    vsel::SetSizeOverride(0);
    g_coverTitle = tourney::CoverTitle(); g_coverSub = tourney::CoverSub(); g_coverPick = tourney::Repick();
    g_rematchCoverSince = GetTickCount();
    g_rematchHue = float((GetTickCount() * 2654435761u) >> 16 & 0xFFFF) / 65536.f;
    InterlockedExchange(&g_rematchCover, 1);
}
void DrawSongBanner() {
    static uint32_t seen = 0, pending = 0;
    static int step = -1;            // steps into the banner (-1 = none)
    static std::string name;
    static int game = 0;
    static bool drew = false;
    const uint32_t ser = music::NowSerial();
    if (ser != seen) { seen = ser; pending = ser; }
    const bool inMatch = InMatch();
    if (!inMatch) { pending = 0; step = -1; }
    if (pending && step < 0 && inMatch && music::SongBanner()) {
        name = music::NowName();
        game = music::NowGame();
        step = 0;
        pending = 0;
    }
    pending = music::SongBanner() ? pending : 0;
    const bool busy = g_rematchCover || assign::IsOpen() || assign::ButtonsOpen();
    const bool tag = !busy && RatioTagNow();
    const int tour = busy ? 0 : TourneyInfoNow();
    if (step < 0 || busy || name.empty()) {
        if (tag || tour) { menuovl::Begin(); if (tag) RatioTag(); if (tour) TourneyInfo(tour); menuovl::End(); drew = true; return; }
        if (drew && !busy) { menuovl::Hide(); drew = false; }
        if (busy && step >= 0) step = -1;
        return;
    }
    constexpr int kIn = 22, kHold = 260, kOut = 20;   // steps (60 per second)
    const int s = step++;
    if (s >= kIn + kHold + kOut) { step = -1; if (!tag && !tour) { menuovl::Hide(); drew = false; } return; }
    auto ease = [](float u) { u = u < 0 ? 0 : u > 1 ? 1 : u; return 1.f - (1.f - u) * (1.f - u) * (1.f - u); };
    // Tab colour as the music selector's chips: MvC2 blue, the collection's games orange, custom green.
    const uint32_t accent = game == music::kGameCustom ? 0xFF40C070 : game == 0 ? 0xFF4C8CFF : 0xFFFF9040;
    const char* tab = music::TabName(game);
    const float titleSize = 40.f, smallSize = 21.f;
    const float textW = (std::max)(menuovl::FontWidth(name.c_str(), titleSize), menuovl::FontWidth("NOW PLAYING  MVC2", smallSize));
    // Where (TheSplitScreenGuy 2026-12-17): regular matches bottom left, just above the power bar (its top ~960 of 1080); Hero Clash
    // (no game HUD up there, the player panel at the bottom) top left.
    const float h = 92.f, y0 = selgame::HeroClash() ? 44.f : 852.f, y1 = y0 + h, slant = 34.f;
    const float panelW = 150.f + textW + 70.f;
    // In: slide from off-screen left (ease-out). Out: slide back left (ease-in).
    float off;
    if (s < kIn) off = -(panelW + slant) * (1.f - ease(float(s) / kIn));
    else if (s >= kIn + kHold) { float u = float(s - kIn - kHold) / kOut; off = -(panelW + slant) * u * u; }
    else off = 0.f;
    const float x1 = off + panelW;   // right edge (bottom corner; the top corner leans right by `slant`)
    menuovl::Begin();
    if (tour) TourneyInfo(tour);
    {   // drop shadow, dark body (slanted right end), accent stripe along the bottom, thin light line on top
        float sh[8] = {off, y0 + 6, x1 + slant + 8, y0 + 6, x1 + 8, y1 + 6, off, y1 + 6};
        menuovl::Quad(sh, 0x60000000);
        float body[8] = {off, y0, x1 + slant, y0, x1, y1, off, y1};
        menuovl::Quad(body, 0xE8101420);
        float hi[8] = {off, y0, x1 + slant, y0, x1 + slant - 0.40f * slant, y0 + 0.40f * h, off, y0 + 0.40f * h};
        menuovl::Quad(hi, 0x18FFFFFF);
        float top[8] = {off, y0, x1 + slant, y0, x1 + slant - 2.f * slant / h, y0 + 2, off, y0 + 2};
        menuovl::Quad(top, 0x70FFFFFF);
        float acc[8] = {off, y1 - 5, x1 + 5.f * slant / h, y1 - 5, x1, y1, off, y1};
        menuovl::Quad(acc, accent);
        // a second, thinner slanted accent at the right end
        float tip[8] = {x1 + slant + 10, y0, x1 + slant + 22, y0, x1 + 22, y1, x1 + 10, y1};
        menuovl::Quad(tip, (accent & 0x00FFFFFF) | 0xC0000000);
    }
    // Shine: one white band sweeps across right after the panel arrives.
    if (s >= kIn && s < kIn + 40) {
        const float u = float(s - kIn) / 40.f, w = 70.f, sx = off - w - slant + (panelW + 2 * w + 2 * slant) * u;
        float q[8] = {(std::min)(sx + slant, x1 + slant), y0, (std::min)(sx + slant + w, x1 + slant), y0, (std::min)(sx + w, x1), y1 - 5, (std::min)(sx, x1), y1 - 5};
        if (q[2] > q[0]) menuovl::Quad(q, 0x28FFFFFF);
    }
    // Music note (drawn: two heads, stems and a beam) in the accent colour, with a little bounce on the beat.
    const float bounce = 3.f * sinf(float(s) * 0.21f);
    {
        const float nx = off + 40.f, ny = y0 + 22.f + bounce, r = 11.f;
        menuovl::Sprite(menuovl::kSprCircle, nx, ny + 34, nx + 2 * r + 2, ny + 34 + 2 * r - 4, accent);
        menuovl::Sprite(menuovl::kSprCircle, nx + 30, ny + 28, nx + 30 + 2 * r + 2, ny + 28 + 2 * r - 4, accent);
        menuovl::Rect(nx + 2 * r - 2, ny + 4, nx + 2 * r + 2, ny + 42, accent);
        menuovl::Rect(nx + 30 + 2 * r - 2, ny - 2, nx + 30 + 2 * r + 2, ny + 36, accent);
        float beam[8] = {nx + 2 * r - 2, ny + 4, nx + 30 + 2 * r + 2, ny - 2, nx + 30 + 2 * r + 2, ny + 8, nx + 2 * r - 2, ny + 14};
        menuovl::Quad(beam, accent);
    }
    // Text: fades / slides in a little after the panel.
    const float tu = ease(float(s - 8) / 18.f);
    const uint32_t ta = uint32_t(255.f * tu) << 24;
    const float tx = off + 118.f - 24.f * (1.f - tu);
    menuovl::FontText(tx, y0 + 9, "NOW PLAYING", smallSize, ta | 0xB8C0D0, 0, false);
    const float nowW = menuovl::FontWidth("NOW PLAYING  ", smallSize);
    menuovl::FontText(tx + nowW, y0 + 9, tab, smallSize, ta | (accent & 0x00FFFFFF), 0, false);
    menuovl::FontText(tx, y0 + 36, name.c_str(), titleSize, ta | 0xFFFFFF, 0, true);
    // Equalizer: 5 bars bouncing at the right of the small line.
    {
        const float ex = tx + nowW + menuovl::FontWidth(tab, smallSize) + 18.f, eb = y0 + 31.f;
        for (int k = 0; k < 5; k++) {
            const float v = 0.35f + 0.65f * fabsf(sinf(float(s) * (0.13f + 0.037f * k) + k * 1.7f));
            menuovl::Rect(ex + k * 7.f, eb - 18.f * v, ex + k * 7.f + 4.f, eb, ta | (accent & 0x00FFFFFF));
        }
    }
    if (tag) RatioTag();
    menuovl::End();
    drew = true;
}

// Cell k has reached its winner screen (seen by its selui instance when its frame was drawn).
bool CellWinScreen(int k) {
    SelectContext(k);
    return selui::WinnerScreenSeen();
}

// After a hidden match's render (inside simul's capture): its select overlays and skins.
void SplitExtras(int k) {
    SelectContext(k);
    selui::Draw();
    skins::Apply(InMatch());
}

// Simultaneous Single Hero, every cell done and both teams won a cell: the cells' winners play one team
// match. Each team's survivors are its pick slots in order of health (healthiest on point); the input
// remap makes the survivors the owners of those slots (slot k of side s = virtual player s + 2k), so the
// select, labels, cursors and the match all show / use the real players. simul has already restored the
// select screen from the split; the preset picks are entered by the feeder.
//
// Deciding round (TheSplitScreenGuy 2026-12-24): two matches with 2-3 heroes each that end 1-1. The two winners play each
// other with their own teams: heroes still standing only (a K.O.'d one is a filler), in the team order the match
// ended with, their health, red health and assist types carried. One player runs the whole side (the other slots
// have no owner), as in a Simultaneous cell; without a controller the side is the CPU's (SimulCpu).
bool StartFollowUp(const int* winner, const int* health, int cells) {
    struct Surv { int player, charId, colorSet, hp, red, order, assist; };
    Surv team[2][3];
    int n[2] = {0, 0};
    const bool teams = selgame::Fighters() > 0;
    for (int k = 0; k < cells && k < vsel::kInstances; k++) {
        int s = winner[k];
        if (s < 0 || s > 1) continue;
        if (teams) {
            simul::CellHero h[6];
            if (n[s] || !simul::CellHeroes(k, h)) continue;
            vsel::SetInstance(k);
            for (int r = 0; r <= selgame::Fighters() && r < 3; r++) {
                const simul::CellHero& c = h[s + 2 * r];
                int id, col;
                if (!vsel::LastPick(s + 2 * r, &id, &col)) { Log("final match: cell %d winner's pick %d unknown", k + 1, r + 1); continue; }
                if (!c.hp) { Log("final match: cell %d winner's char 0x%02X is K.O.'d: stays out", k + 1, id); continue; }
                team[s][n[s]++] = Surv{2 * k + s, id, col, c.hp, (std::max)(c.red, c.hp), c.order, c.assist % 3};
            }
            vsel::SetInstance(0);
            continue;
        }
        vsel::SetInstance(k);
        int id, col;
        bool ok = vsel::LastPick(s, &id, &col);   // in cell k, side s's slot 1 owner is virtual player s
        vsel::SetInstance(0);
        if (!ok) { Log("final match: cell %d winner's pick unknown", k + 1); continue; }
        team[s][n[s]++] = Surv{2 * k + s, id, col, health[k], health[k], 0, 0};
    }
    if (n[0] == 0 || n[1] == 0) return false;
    int map[6] = {-1, -1, -1, -1, -1, -1};
    vsel::PresetPick picks[2][3] = {};
    for (int s = 0; s < 2; s++) {
        std::stable_sort(team[s], team[s] + n[s], [teams](const Surv& a, const Surv& b) { return teams ? a.order < b.order : a.hp > b.hp; });
        for (int k = 0; k < n[s]; k++) {
            if (!teams || k == 0) map[s + 2 * k] = team[s][k].player;
            picks[s][k] = vsel::PresetPick{team[s][k].charId, team[s][k].colorSet};
            g_fuHealth[s][k] = team[s][k].hp;
            g_fuRed[s][k] = team[s][k].red;
            if (teams) g_assistSaved[s + 2 * k] = static_cast<uint8_t>(team[s][k].assist);
            Log("final match: side %d slot %d = player %d, char 0x%02X, colour %d, health %d (red %d), assist %c", s + 1, k + 1,
                team[s][k].player + 1, team[s][k].charId, team[s][k].colorSet, team[s][k].hp, team[s][k].red, "abg"[team[s][k].assist]);
        }
    }
    input::SetRemap(map);
    vsel::SetPreset(n, picks);
    if (teams) InterlockedExchange(&g_assistRestore, 1);   // the chosen assist types (AssistMemory; a preset enters the default ones)
    g_followUp = true;
    g_fuSeenMatch = false;
    g_fuMatchFrame = 0;
    g_fuChar[0] = picks[0][0].charId;
    g_fuChar[1] = picks[1][0].charId;
    Log("final match: %d vs %d", n[0], n[1]);
    return true;
}

// Follow-up fight: health carried from the cells plus 10% of full (regen). The fight's first frames
// (intro) fill health, so for a while each fighter is capped at its target.
void FollowUpFrame() {
    if (!g_followUp) return;
    bool fight = InMatch();
    if (fight) {
        if (!g_fuSeenMatch) Log("final match: match loading");
        g_fuSeenMatch = true;
        if (g_fuMatchFrame < 240) {
            __try {
                uintptr_t st = Read<uintptr_t>(game::kStatePtr);
                // The fighters are in (VERSUS screen over) once both points show the preset characters;
                // the intro then fills health, so the cap runs for a while from there.
                bool loaded = st &&
                    *reinterpret_cast<uint8_t*>(st + game::kCharRecBase + game::kRecCharId) == g_fuChar[0] &&
                    *reinterpret_cast<uint8_t*>(st + game::kCharRecBase + game::kSideBlockStride + game::kRecCharId) == g_fuChar[1];
                if (loaded && g_fuMatchFrame++ == 0) Log("final match: fighters in");
                for (int s = 0; s < 2 && st; s++)
                    for (int k = 0; k < vsel::TeamSize(s) && k < 3; k++) {
                        uintptr_t rec = st + game::kCharRecBase + (s + k * 2) * game::kSideBlockStride;
                        auto* hp = reinterpret_cast<uint16_t*>(rec + game::kCharHealth);
                        auto* red = reinterpret_cast<uint16_t*>(rec + game::kCharRedHealth);
                        int full = 144;
                        int target = g_fuHealth[s][k] + full / 10;
                        if (target > full) target = full;
                        if (target < 1) target = 1;
                        if (*hp > target) *hp = static_cast<uint16_t>(target);
                        int redTarget = (std::max)(target, (std::min)(full, g_fuRed[s][k] + full / 10));
                        if (*red > redTarget) *red = static_cast<uint16_t>(redTarget);
                    }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
            if (g_fuMatchFrame == 240) { g_fuMatchFrame++; Log("final match: carried health set"); }
        }
        // Debug (testing the end of the final match): Ctrl+Shift+F4 drops team 2 to 0 health.
        static bool keyWas = false;
        auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0 || testkeys::Held(vk); };
        bool key = input::DevKeys() && down(VK_F4) && down(VK_CONTROL) && down(VK_SHIFT);
        if (key && !keyWas) {
            __try {
                uintptr_t st = Read<uintptr_t>(game::kStatePtr);
                for (int k = 0; k < 3 && st; k++) {
                    const uintptr_t rec = st + game::kCharRecBase + (1 + k * 2) * game::kSideBlockStride;
                    *reinterpret_cast<uint16_t*>(rec + game::kCharHealth) = 0;
                    *reinterpret_cast<uint16_t*>(rec + game::kCharRedHealth) = 0;   // (else a partner off screen regains health)
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
            Log("final match: debug: team 2 at 0 health");
        }
        keyWas = key;
    } else if (g_fuSeenMatch || g_mode != Mode::Party) {
        g_followUp = false;
        input::SetRemap(nullptr);
        Log("final match: over");
    }
}

// Simultaneous prototype callbacks: one MvC2 step on the live state, and a player's raw word.
void SimStep() {
    KillFillers();
    g_origStep();
    KillFillers();
}
uint32_t SimWord(int p) { return input::Connected(p) ? input::Word(p) : 0; }
uint32_t SimFilter(int p, int side, uint32_t w) {   // (that match is the live one now)
    if (!input::Connected(p) || !InMatch()) return w;
    return OneButtonWord(p, side, ReadTeam(side).pointSlot, w);
}
bool SimConnected(int p) { return input::Connected(p); }
bool g_simLaunched = false;   // this fight was already split for Match Type Simultaneous

// ---- Hero Clash experiments (E1, NOTES "Free-for-all"), debug only ------------------------------------
// Driven by a command file next to the DLL: clash_cmd.txt, one command per line, read + deleted every 15
// frames. Commands: dump | enter | hold on|off | order0 on|off | log on|off.
//   enter  = bring every off-screen living fighter in like the game's partner entry (FUN_14061F030 +0x364
//            path: +0x00 = 1, +0x04 = 1, FUN_140635AD0(rec, 0x1C), +0x31D = 0x708, facing + position).
//   hold   = keep +0x00 = 1 on all six records every frame.  order0 = keep +0x569 = 0 on team 1's records.
int g_hyperDumps = 0, g_hyperGap = 12;   // test: clash_cmd 'hyperdump N' = dump the game's commands of N hyper frames (logs\cmds_hyper_k.txt)
namespace clash {
bool g_hold = false, g_order0 = false, g_log = false;
uint64_t g_traceUntil = 0;   // frame until which FighterFrame traces cross-record changes
void CamLock();
// Everything here only runs in a Party Edition game launched with Players = Hero Clash (Versus or Training).
bool Enabled() { return g_mode == Mode::Party && !Online() && selgame::HeroClash(); }
std::wstring CmdPath() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(g_self, path, MAX_PATH);
    std::wstring dir = path;
    return dir.substr(0, dir.find_last_of(L"\\/")) + L"\\clash_cmd.txt";
}
uintptr_t Rec(uintptr_t st, int i) { return st + game::kCharRecBase + i * game::kSideBlockStride; }
void Dump(const char* why) {
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        for (int i = 0; i < 6; i++) {
            uintptr_t r = Rec(st, i);
            auto* b = reinterpret_cast<uint8_t*>(r);
            Log("clash %s: rec%d on=%d vis170=%d ch=%02X side=%d st4=%d st5=%d s280=%02X ord=%d hp=%d x=%.0f y=%.0f in668=%04X held488=%04X opp=%llX spd=%.2f/%.2f/%.2f/%.2f/%.2f b6..7=%d/%d 2f3=%d 2a9=%d",
                why, i, b[0], b[0x170], b[1], b[2], b[4], b[5], b[0x280], b[0x569], Read<uint16_t>(r + game::kCharHealth),
                Read<float>(r + 0x50), Read<float>(r + 0x54), Read<uint16_t>(r + 0x668), Read<uint16_t>(r + 0x488),
                (unsigned long long)(Read<uintptr_t>(r + 0x2C0) ? Read<uintptr_t>(r + 0x2C0) - st : 0),
                Read<float>(r + 0x90), Read<float>(r + 0x94), Read<float>(r + 0x98), Read<float>(r + 0x9C),
                Read<float>(r + 0x14C), b[6], b[7], b[0x2F3], b[0x2A9]);
        }
        Log("clash %s: cam x=%.0f y=%.0f edges %.0f..%.0f targets %llX %llX", why, Read<float>(st + 0x6914),
            Read<float>(st + 0x6918), Read<float>(st + 0x6990), Read<float>(st + 0x6994),
            (unsigned long long)(Read<uintptr_t>(st + 0x6A08) - st), (unsigned long long)(Read<uintptr_t>(st + 0x6A10) - st));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
void Enter() {
    using AnimFn = void (*)(uintptr_t, uint8_t);
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        int n = 0;
        for (int i = 0; i < 6; i++) {
            uintptr_t r = Rec(st, i);
            auto* b = reinterpret_cast<uint8_t*>(r);
            if (b[0] || Read<uint16_t>(r + game::kCharHealth) == 0) continue;
            uintptr_t pt = Read<uintptr_t>(game::kTeamTablePtr) ? Read<uintptr_t>(Read<uintptr_t>(game::kTeamTablePtr) + 0x20 + b[2] * 0x18) : 0;
            if (!pt) continue;
            b[0] = 1;
            b[0x170] = 0;
            *reinterpret_cast<uint32_t*>(r + 4) = 1;
            reinterpret_cast<AnimFn>(0x140635AD0)(r, 0x1C);
            *reinterpret_cast<uint16_t*>(r + 0x31D) = 0x708;
            uint8_t face = *reinterpret_cast<uint8_t*>(pt + 0x282);
            *reinterpret_cast<uint16_t*>(r + 0x174) = face;
            b[0x282] = face;
            float dx = (b[2] ? 1.f : -1.f) * 90.f * (b[0x569] ? b[0x569] : 1);   // behind the point
            *reinterpret_cast<float*>(r + 0x50) = Read<float>(pt + 0x50) + dx;
            *reinterpret_cast<float*>(r + 0x54) = Read<float>(pt + 0x54);
            *reinterpret_cast<float*>(r + 0x58) = Read<float>(pt + 0x58);
            b[0x18D] = 0xFF;
            *reinterpret_cast<uint32_t*>(r + 0x488) = 0;
            *reinterpret_cast<uint64_t*>(r + 0x490) = 0;
            n++;
        }
        Log("clash: enter -> %d fighters brought in", n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("clash: enter crashed (caught)");
    }
}
// Where a hero may stand when it is put into the fight (2026-12-26). GroundAt: the platform / box top / ramp under a place (a
// little over it counts too), else the floor. StartX: never in a box, nor cut off from `from` by a wall nobody can jump over.
bool BoxAt(float x, float y); float GroundAt(uintptr_t rec, float x, float y); float FreeX(float x, float y); float StartX(float x, float y, float from); void Footing(float& x, float& y); float Support(float x, float y);
// The ground each hero starts on, its floor until the fight begins (2026-12-26: Iron Man, Storm and Magneto move below the deck's
// height in their intros; the deck was no floor for them any more, they fell through and were out as the fight started).
float g_introY[6] = {-3000.f, -3000.f, -3000.f, -3000.f, -3000.f, -3000.f};
float g_spawn[64]; int g_spawnN = 0;   // the stage's spawn points (x, y), read at the round's start
void Upright(uintptr_t r, int i);   // (below, at ReturnParked)
uint32_t Rnd() {
    static uint32_t s = 0;
    if (!s) { LARGE_INTEGER q; QueryPerformanceCounter(&q); s = static_cast<uint32_t>(q.QuadPart ^ (q.QuadPart >> 32)) | 1u; }
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return s;
}
// Hero Clash: every hero starts at a random one of the stage's spawn points, or of the six usual places (TheSplitScreenGuy 2026-12-26: "make
// spawns truly random, so i dont spawn in the same place over and over"). Not where it started last time, not on top of
// each other where there is room, all inside the widest view. Team Play: each team on its own side, which one is random.
float g_startMid = 0.f;   // the middle of the starting places (CameraOn)
bool BossNow();
void RandomStarts(const float (*c)[2], int n, float* sx, float* sy) {
    static int last[6] = {-1, -1, -1, -1, -1, -1};
    int seat[6], ns = 0, pick[6] = {}, idx[32];
    for (int i = 0; i < 6; i++) if ((i >> 1) < vsel::TeamSize(i & 1)) seat[ns++] = i;
    if (n < 6 || n > 32 || !ns) return;
    const float mw = customstage::MatchMaxWidth(), view = (mw >= 640.f ? (std::min)(mw, 3200.f) : 1920.f) - 160.f;
    const bool boss = BossNow(), team = selgame::TeamPlay() || boss;   // (Boss Clash: the boss at one end, the five beyond)
    for (int k = 0; k < n; k++) idx[k] = k;
    auto side = [boss](int i) { return boss ? int(i == selgame::kBossRec) : i & 1; };
    bool ok = false;
    for (int t = 0; t < 240 && !ok; t++) {
        const float gap = t < 80 ? 150.f : t < 160 ? 80.f : 0.f;
        for (int k = n - 1; k > 0; k--) std::swap(idx[k], idx[Rnd() % (k + 1)]);
        float lo = 1e9f, hi = -1e9f;
        int got = 0;
        for (int k = 0; k < n && got < ns; k++) {
            const float* p = c[idx[k]];
            bool fits = team || t >= 200 || idx[k] != last[seat[got]];
            for (int j = 0; j < got && fits; j++) fits = std::fabs(c[pick[j]][0] - p[0]) >= gap || std::fabs(c[pick[j]][1] - p[1]) >= 120.f;
            if (!fits) continue;
            pick[got++] = idx[k];
            lo = (std::min)(lo, p[0]); hi = (std::max)(hi, p[0]);
        }
        ok = got == ns && hi - lo <= view;
    }
    if (!ok) return;   // (points too far apart for one view: the first six)
    if (team) {
        std::sort(pick, pick + ns, [c](int a, int b) { return c[a][0] < c[b][0]; });
        const int first = Rnd() & 1;
        int order[6], m = 0;
        for (int s : {first, first ^ 1}) for (int q = 0; q < ns; q++) if (side(seat[q]) == s) order[m++] = seat[q];
        int na = 0;
        for (int q = 0; q < ns; q++) na += side(seat[q]) == first;
        for (int k = na - 1; k > 0; k--) std::swap(pick[k], pick[Rnd() % (k + 1)]);
        for (int k = ns - 1; k > na; k--) std::swap(pick[k], pick[na + Rnd() % (k - na + 1)]);
        for (int q = 0; q < ns; q++) seat[q] = order[q];
    }
    float lo = 1e9f, hi = -1e9f;
    for (int q = 0; q < ns; q++) {
        const int i = seat[q];
        sx[i] = c[pick[q]][0]; sy[i] = c[pick[q]][1]; last[i] = pick[q];
        lo = (std::min)(lo, sx[i]); hi = (std::max)(hi, sx[i]);
    }
    g_startMid = (lo + hi) * 0.5f;
}
// spawn / spawn1: put every living off-screen fighter in the way the round (Training reset, mode handler
// case 9) puts the points in: +0x00 = 1, u32 +0x04 = 0x100 (spawn) or 1 (spawn1), then the full fighter
// init FUN_140623680(rec) (clears +0x280.., sets the opponent, character setup), then a position.
void Spawn(uint32_t st4) {
    using InitFn = void (*)(uintptr_t);
    static const float kX[6] = {-213, 213, -80, 80, -300, 300};
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        int n = 0;
        // The stage's spawn points, else the usual places, moved clear of the stage's boxes (RandomStarts: who gets which).
        g_spawnN = selgame::HeroClash() && !selgame::ArcadeLaunch() ? customstage::MatchSpawns(g_spawn, 32) : 0;
        const float mid = Read<float>(st + 0x6914);
        float sx[6], sy[6];
        const float from = FreeX(mid, 0.f);
        float c[32][2];
        const int nc = g_spawnN >= 6 ? g_spawnN : 6;
        for (int i = 0; i < nc; i++) {
            c[i][1] = g_spawnN ? g_spawn[2 * i + 1] : 0.f;
            c[i][0] = g_spawnN ? FreeX(g_spawn[2 * i], c[i][1]) : StartX(mid + kX[i], 0.f, from);
            Footing(c[i][0], c[i][1]);
        }
        g_startMid = 0.f;
        for (int i = 0; i < 6; i++) { sx[i] = c[i][0]; sy[i] = c[i][1]; g_startMid += sx[i] / 6.f; }
        const bool shuffled = st4 != 1 && selgame::HeroClash() && !selgame::ArcadeLaunch();
        if (shuffled) RandomStarts(c, nc, sx, sy);
        for (int i = 0; i < 6; i++) g_introY[i] = GroundAt(Rec(st, i), sx[i], sy[i]);
        // Everyone looks at the middle: the left point's facing for those left of it, the right one's for the others.
        const uint8_t look[2] = {Read<uint8_t>(Rec(st, 0) + 0x174), Read<uint8_t>(Rec(st, 1) + 0x174)};
        const bool turn = shuffled && look[0] != look[1];
        for (int i = 0; i < 2; i++) {   // the two points are placed by the game: moved over (their intro may walk in from there)
            const bool flip = turn && (sx[i] < g_startMid ? 0 : 1) != i;
            if (sx[i] == mid + kX[i] && sy[i] == 0.f && !flip) continue;
            const uintptr_t r = Rec(st, i);
            if (flip) {   // (from the other side: the way in is mirrored too)
                *reinterpret_cast<uint16_t*>(r + 0x174) = look[i ^ 1];
                *reinterpret_cast<uint8_t*>(r + 0x282) = look[i ^ 1];
                float& x = *reinterpret_cast<float*>(r + 0x50);
                x = 2.f * (mid + kX[i]) - x;
                *reinterpret_cast<float*>(r + 0x78) = -Read<float>(r + 0x78);
                *reinterpret_cast<float*>(r + 0x84) = -Read<float>(r + 0x84);
            }
            const float ox = Read<float>(r + 0x50), oy = Read<float>(r + 0x54);
            const float g = GroundAt(r, sx[i], sy[i]) - Read<float>(r + 0x574);
            *reinterpret_cast<float*>(r + 0x50) = ox + sx[i] - (mid + kX[i]);
            *reinterpret_cast<float*>(r + 0x54) = oy + g;
            Log("clash: P%d starts at %.0f, %.0f (was %.0f, %.0f)", i + 1, Read<float>(r + 0x50), Read<float>(r + 0x54), ox, oy);
        }
        for (int i = 2; i < 6; i++) {
            uintptr_t r = Rec(st, i);
            auto* b = reinterpret_cast<uint8_t*>(r);
            if (b[0] || (st4 == 1 && Read<uint16_t>(r + game::kCharHealth) == 0)) continue;
            if ((i >> 1) >= vsel::TeamSize(i & 1)) continue;   // no fighter on this seat (Hero Clash 2..5 fighters)
            uintptr_t pt = Rec(st, b[2]);   // same team's first record (on point at the round start)
            *reinterpret_cast<uint16_t*>(r + 0x174) = turn ? look[sx[i] < g_startMid ? 0 : 1] : *reinterpret_cast<uint16_t*>(pt + 0x174);
            if (turn) b[0x282] = b[0x174];
            b[0] = 1;
            *reinterpret_cast<uint32_t*>(r + 4) = st4 ? st4 : Read<uint32_t>(pt + 4);
            // Intro step (+0x06) at most 1, as with nearly every point: Dr. Doom is at step 2 already here, and a
            // teammate whose intro has only steps 0 and 1 (Strider) jumped through its table's end (crash 14067A2DB, 2026-12-24).
            // The inner step (+0x07) always from its start: Sakura's intro is at inner step 5 here, and Wolverine's (bone claws)
            // table is shorter (null call from 140738C2B / 140736E8D, returning to 14064109A; 2026-12-28, 2 of 2 starts).
            if (!st4) { if (b[6] > 1) b[6] = 1; b[7] = 0; }
            *reinterpret_cast<uint16_t*>(r + game::kCharHealth) = Read<uint16_t>(pt + game::kCharHealth);
            *reinterpret_cast<uint16_t*>(r + game::kCharRedHealth) = Read<uint16_t>(pt + game::kCharRedHealth);
            Upright(r, i);
            reinterpret_cast<InitFn>(0x140623680)(r);
            // Then the game's own "point is off screen -> bring it in at neutral" (FUN_14061EBE0 top):
            // +0x2A1 = 60, +0x00 = 1, +0x04 = 1, +0x05 = 0, FUN_140635AD0(rec, 0) (action 0 = neutral).
            // (Only for a mid-fight spawn; st4 0x100 = the points' intro state, left to the game.)
            using ActFn = void (*)(uintptr_t, uint8_t);
            if (st4 == 1) {
                b[0x2A1] = 0x3C;
                b[0] = 1;
                b[4] = 1;
                b[5] = 0;
                reinterpret_cast<ActFn>(0x140635AD0)(r, 0);
            }
            b[0x170] = 1;   // drawn (the points have 1; teammates stay invisible without it)
            *reinterpret_cast<float*>(r + 0x50) = sx[i];
            // On the ground (its own floor height +0x574, set at the match start), not the point's y: a point
            // whose intro starts in the air left its teammates hanging mid-air (TheSplitScreenGuy: Felicia, Mega Man, Jill).
            *reinterpret_cast<float*>(r + 0x54) = GroundAt(r, sx[i], sy[i]);
            *reinterpret_cast<float*>(r + 0x58) = Read<float>(pt + 0x58);
            if (sx[i] != mid + kX[i] || sy[i] != 0.f) Log("clash: P%d starts at %.0f, %.0f", i + 1, sx[i], Read<float>(r + 0x54));
            n++;
        }
        Log("clash: spawn (st4 %X) -> %d fighters (points at intro step %d / %d)", st4, n, Read<uint8_t>(Rec(st, 0) + 6), Read<uint8_t>(Rec(st, 1) + 6));
        g_traceUntil = g_frame + 120;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("clash: spawn crashed (caught)");
    }
}
// Hero Clash hooks (installed once, then switched by g_pointFix):
// - FighterFrame: the 5 `CALL FUN_14063E4A0` sites in FUN_14061F030 (per-fighter update): every fighter runs
//   its update as if it were its team's point (+0x569 = 0 only during its own call, restored afterwards, so
//   the team table rebuilt from +0x569 after all fighters ran stays intact).
// - Recall: the 2 `CALL FUN_14061EBE0(point, partner1, partner2)` sites in FUN_14061F030 (per team, every
//   frame: sends any on-screen partner out with action 0x1C = assist recall / leave screen) are skipped.
// The rel32 calls go to jmp [rip] stubs on a page allocated just below the exe image (functions are
// 16-byte aligned, so the exe has no padding run long enough for a 14-byte stub).
bool g_pointFix = false;
// Per-player hyper meters (TheSplitScreenGuy 2026-11-22). MvC2 keeps one meter per team: level u8 S+0x3255A + side and
// gauge u16 S+0x32556 + side * 2 (= team table T + 0x7A + side / T + 0x76 + side * 2). Each hero record
// reaches it through its own pointers, set at the match start (FUN_1406233b0): **+0x558 = gauge pointer,
// +0x560 = level pointer**. In Hero Clash each hero's pointers go to its own g_meter[i] instead, so every
// gain (hits, blocked hits, projectiles, being hit) and every super's cost is that hero's alone. The HUD's
// meter (FUN_140651a80) still reads the team slot; it is hidden in Hero Clash and the panel reads g_meter.
struct Meter { uint16_t gauge = 0; uint8_t lv = 0; uint8_t pad = 0; };
Meter g_meter[6];
bool g_meterOn = false;
void MeterPoint(uintptr_t st) {   // (re)aims every hero's meter pointers at its own meter
    for (int i = 0; i < 6; i++) {
        uintptr_t r = st + game::kCharRecBase + i * game::kSideBlockStride;
        *reinterpret_cast<void**>(r + 0x558) = &g_meter[i].gauge;
        *reinterpret_cast<void**>(r + 0x560) = &g_meter[i].lv;
    }
}constexpr uintptr_t kFighterFrame = 0x14063E4A0, kRecall = 0x14061EBE0;
const uintptr_t kFighterCalls[5] = {0x14061F3D8, 0x14061F3F0, 0x14061F42A, 0x14061F45A, 0x14061F472};
const uintptr_t kRecallCalls[2] = {0x14061F1C3, 0x14061F1E4};
extern bool g_ffa;
// Makes `att` its team's point and `tgt` (a hero of the other team) the other team's point: orders +0x569 = 0
// and team-table point slots T+0x20+side*0x18; Restore puts everything back (orders only if still 0).
// A target on the attacker's own original team (TheSplitScreenGuy: Rogue's grab super must work on her teammates too)
// has its side byte +0x02 flipped for the same time, so it is the other team's point.
struct PointSwap {
    uintptr_t* slot[2] = {};
    uintptr_t oldSlot[2] = {};
    uint8_t* rec[2] = {};
    uint8_t oldOrd[2] = {};
    uint8_t oldSide = 0;
    bool flipped = false;
    bool on = false;
    void Apply(uintptr_t att, uintptr_t tgt) {
        __try {
            uintptr_t st = Read<uintptr_t>(game::kStatePtr), tt = Read<uintptr_t>(game::kTeamTablePtr);
            if (!st || !tt || att == tgt) return;
            bool okA = false, okT = false;
            for (int j = 0; j < 6; j++) { if (att == Rec(st, j)) okA = true; if (tgt == Rec(st, j)) okT = true; }
            if (!okA || !okT) return;
            uint8_t* t = reinterpret_cast<uint8_t*>(tgt);
            rec[1] = t;
            oldSide = t[2];
            if ((t[2] & 1) == (Read<uint8_t>(att + 2) & 1)) { t[2] ^= 1; flipped = true; }
            uintptr_t r[2] = {att, tgt};
            for (int k = 0; k < 2; k++) {
                rec[k] = reinterpret_cast<uint8_t*>(r[k]);
                int s = rec[k][2] & 1;
                slot[k] = reinterpret_cast<uintptr_t*>(tt + 0x20 + s * 0x18);
                oldSlot[k] = *slot[k];
                oldOrd[k] = rec[k][0x569];
                *slot[k] = r[k];
                rec[k][0x569] = 0;
            }
            on = true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    void Restore() {
        if (!on && !flipped) return;
        if (on)
            for (int k = 1; k >= 0; k--) {
                if (rec[k][0x569] == 0) rec[k][0x569] = oldOrd[k];
                *slot[k] = oldSlot[k];
            }
        if (flipped) rec[1][2] = oldSide;
        on = flipped = false;
    }
};
// - HitApply (Hero Clash): the hit resolution FUN_14063A4A0(victim, attacking object), called at 0x1406218EA
//   in FUN_140621690 after the hit pass, runs with the attacking fighter (victim +0x250) and the victim as
//   their teams' points (PointSwap): grab supers decide there whether the grab takes, and only did on the
//   other team's point (TheSplitScreenGuy 2026-11-22: Rogue's down-forward + LP+HP grab super only on P1 / P2).
constexpr uintptr_t kHitApply = 0x14063A4A0;
const uintptr_t kHitApplyCall[1] = {0x1406218EA};
// Hurt boxes (TheSplitScreenGuy 2026-12-26: "hurtboxes too, to inflict damage on characters and knock them back"), Hero Clash only. A
// hero touching one is marked as hit the way the game's own hit test does it (FUN_140621C90: +0x22B, +0x248 = the
// attacking object, +0x250 = its fighter), by a made-up object with an attack of ours (0x1C bytes: +0 damage, +1 reaction
// (2 = the knockdown flight a K.O. uses), +2 flags (8 = can't be blocked), +5 hit stop, +8 / +9 angle / speed, +0xB spark, +0xE 0x40 =
// no meter for the attacker, +0x12 0x10 = no combo count). The game's hit resolution, run right after, does the rest:
// damage, sound, the hit pose, K.O. Its "attacker" is the hero itself, so nobody gets the credit.
float g_hurt[8 * 64]; int g_hurtN = 0;   // x0, x1, bottom, top, slope, damage %, knockback 1..4, launch height (0 = the hit's own)
float g_hurtV[64] = {};   // how fast each one moves sideways ("boxesMove"), units a frame
float g_lift[6] = {}; uint64_t g_liftAt[6] = {};   // a launch height waiting for the flight to start (LiftFly)
alignas(16) uint8_t g_hurtObj[6][0x800];
alignas(16) uint8_t g_hurtAtk[6][0x40];
alignas(16) int16_t g_hurtBoxes[8] = {0, 8, 0, 8, 0, 8, 0, 8};
uint8_t g_hurtDir[6] = {};
bool FightPhase();
void HurtHits(uintptr_t st) {
    static uint64_t last[6] = {};
    if (!g_hurtN || !g_ffa || !g_pointFix || !FightPhase()) return;
    for (int i = 0; i < 6; i++) {
        const uintptr_t r = Rec(st, i);
        auto* b = reinterpret_cast<uint8_t*>(r);
        // not hittable (+0x229 = 0: just back in, getting up ...), already hit in this frame, held in a throw, hurt a second ago
        if (!b[0] || Read<uint16_t>(r + game::kCharHealth) == 0 || !b[0x229] || b[0x22B] || b[5] == 2 || g_frame - last[i] < 60) continue;
        const float x = Read<float>(r + 0x50), y = Read<float>(r + 0x54);
        for (int k = 0; k < g_hurtN; k++) {
            const float* q = g_hurt + 8 * k;
            if (x < q[0] - 30.f || x > q[1] + 30.f) continue;
            const float mid = (q[0] + q[1]) * 0.5f, up = q[4] * ((x < q[0] ? q[0] : x > q[1] ? q[1] : x) - mid);
            if (y >= q[3] + up || y + 100.f <= q[2] + up) continue;
            last[i] = g_frame;
            const int push = q[6] < 1.5f ? 0 : q[6] < 2.5f ? 1 : q[6] < 3.5f ? 2 : 3;
            static const uint8_t kSpeed[4] = {5, 9, 14, 20};   // (13 threw a hero 860 units, over a 440 high tower)
            uint8_t* a = g_hurtAtk[i];
            memset(a, 0, sizeof(g_hurtAtk[i]));
            const float dmg = q[5] * 1.44f + 0.5f;
            a[0] = static_cast<uint8_t>(dmg < 1.f ? 1.f : dmg > 200.f ? 200.f : dmg);
            a[1] = 2; a[2] = 8; a[5] = 8;   // (+3 = 3 gave the electric shock look)
            a[8] = 0x1E; a[9] = kSpeed[push]; a[0xB] = 1; a[0xE] = 0x41; a[0x12] = 0x10;
            uint8_t* o = g_hurtObj[i];
            memset(o, 0, sizeof(g_hurtObj[i]));
            o[0] = 1; o[3] = 1; o[0x228] = 2; o[0x230] = static_cast<uint8_t>(i);
            *reinterpret_cast<float*>(o + 0x50) = x; *reinterpret_cast<float*>(o + 0x54) = y + 60.f; *reinterpret_cast<float*>(o + 0x58) = Read<float>(r + 0x58);
            *reinterpret_cast<float*>(o + 0x6C) = *reinterpret_cast<float*>(o + 0x70) = 1.f;
            *reinterpret_cast<uintptr_t*>(o + 0x1D0) = reinterpret_cast<uintptr_t>(g_hurtBoxes);
            *reinterpret_cast<uintptr_t*>(o + 0x1D8) = reinterpret_cast<uintptr_t>(a);
            *reinterpret_cast<uintptr_t*>(o + 0x240) = r;
            *reinterpret_cast<uintptr_t*>(o + 0x258) = reinterpret_cast<uintptr_t>(a);   // (an armoured hero looks at its flags there: Colossus 0x140722C20, Sakura 0x1406EBC80, Captain America 0x140693F80; it was null: crash 2026-12-28, Colossus in the serpent's jaws)
            g_lift[i] = q[7]; g_liftAt[i] = g_frame;
            const uintptr_t part = Read<uintptr_t>(r + 0x260);
            *reinterpret_cast<uintptr_t*>(r + 0x248) = reinterpret_cast<uintptr_t>(o);
            *reinterpret_cast<uintptr_t*>(r + 0x250) = r;
            *reinterpret_cast<uintptr_t*>(r + 0x258) = reinterpret_cast<uintptr_t>(a);
            *reinterpret_cast<uint16_t*>(r + 0x236) = part ? Read<uint16_t>(part + 4) & 0x1FFF : 0;
            b[0x22C] = a[5]; b[0x22E] = 0; b[0x22B] = 1;
            // away from the box: from its middle, or over a wide one back where it came from
            const float vx = Read<float>(r + 0x78);
            g_hurtDir[i] = std::fabs(g_hurtV[k]) > 3.f ? g_hurtV[k] > 0.f   // (a moving one: the way it goes)
                : x < q[0] + 40.f ? 0 : x > q[1] - 40.f ? 1 : std::fabs(vx) > 0.5f ? (vx < 0.f) : x > mid;
            Log("clash: rec%d (ch %02X) touches hurt box %d (x %.0f..%.0f, y %.0f..%.0f, moving %.1f) at %.0f, %.0f: health %d, thrown %s", i, b[1], k + 1, q[0], q[1], q[2], q[3], g_hurtV[k], x, y, Read<uint16_t>(r + game::kCharHealth), g_hurtDir[i] ? "right" : "left");
            break;
        }
    }
}
// Snapback ("knock a hero out, tag in the next one"): the attacking object's +0x22F names the partner to bring in; the reaction
// 0x1406387D0 then marks the victim (+0x367, +0x2F3 = 0xC) and it leaves the view hidden. With all heroes on the field nobody comes in,
// so it hung there until ReturnParked freed it (Dr. Doom on Marrow, 2026-12-27; only records 0 / 1, order 0). Without the partner
// number the game's own "nobody left" branch runs: a plain knockdown flight. PinStart makes the pinball of it.
void PinStart(int i, uintptr_t r);
bool SnapbackHit(uintptr_t victim, uintptr_t att) {
    const uintptr_t list = Read<uintptr_t>(att + 0x1D8);
    if (!list || !Read<uint8_t>(att + 0x22F)) return false;
    const uint8_t kind = Read<uint8_t>(list + (Read<uint8_t>(victim + 0x22E) & 0x7F) * 0x1C + 1) & 0x1F;
    return kind < 0x16 && Read<uintptr_t>(0x140A75860 + kind * 8) == 0x1406387D0;
}
// ---- Boss Clash (2026-12-30): record kBossRec with super armor against the five others ----------------------------------
// The armor is the game's own (Captain America, Sakura, Colossus: FUN_14063A4A0 marks the attacking object +0x22A |= 0x10 and only plays
// the spark, FUN_140639C80), for every hero and without an end. The mark also makes moves that grab after a hit let go (FUN_1406362C0).
// The game's armor takes no damage; the boss does, the same the hit would do. A hyper that lands (attack flags +2 & 0x20, what the game's
// own armor gives way to as well; or its hero in the hyper action 0x1D) breaks the armor for BossArmorBack frames, and that hit is a
// normal one. The armor comes back once the time is up and the boss is on its feet. While it is on, nobody can grab the boss but in a hyper
// (ThrowBox). Damage to the boss is divided by its Health setting (selgame::BossHealth, RatioScale).
int g_armorFull = 600;   // frames this break lasts (boss screen: Armor returns, TheSplitScreenGuy 2026-12-30)
constexpr uint32_t kArmorBlue = 0x40A8FF;
uint32_t g_armorRgb = kArmorBlue;   // the armor's colour: the boss's skin's own, else blue (BossTick)
uint32_t ArmorMix(uint32_t to, float k) {   // -> ARGB, k towards to
    uint32_t o = 0xFF000000;
    for (int s = 0; s < 24; s += 8) o |= uint32_t((g_armorRgb >> s & 255) * (1.f - k) + (to >> s & 255) * k + 0.5f) << s;
    return o;
}
bool g_armor = true, g_hurtNow = false;
int g_armorLeft = 0;       // frames until it is back
uint64_t g_armorHit = 0;   // the last hit it took (frame)
// Hypers to break (TheSplitScreenGuy 2026-12-30: 1 to 5, selgame::BossArmor): one hyper counts once, however often it hits. A new one = its hero went
// into the hyper action again (g_hyperN, BossTick), or no hyper hit of that hero for two seconds (projectiles that outlive the action).
int g_armorTook = 0;       // hypers it took since it is up (breaks by damage: health the boss lost behind it)
int ArmorNeeds() { const int d = selgame::BossArmorDmg(); return d ? (std::max)(1, 144 * d / 100) : selgame::BossArmor(); }
bool ArmorTakes(int n, const char* why, int by);
uint32_t g_hyperN[6] = {}, g_hyperSeen[6] = {};
uint64_t g_hyperAt[6] = {};
bool RatioNow();
int RatioScale(uintptr_t rec, int dmg);
extern int g_ratioCarry[6];
bool BossNow() { return g_mode == Mode::Party && !Online() && !g_sessionVanilla && selgame::BossClash(); }
void BreakArmor(const char* why, int by) {
    g_armor = false;
    g_armorLeft = g_armorFull = selgame::BossArmorBack();
    g_armorTook = 0;
    Log("boss: armor broken by rec%d (%s)", by, why);
}
bool HyperHits(int by, const char* why) {   // a hyper of record by connects with the armor: true = the armor is broken now
    const bool fresh = !g_hyperAt[by] || g_frame - g_hyperAt[by] > 120 || (g_hyperN[by] != g_hyperSeen[by] && g_frame - g_hyperAt[by] > 20);
    g_hyperAt[by] = g_frame;
    g_hyperSeen[by] = g_hyperN[by];
    return fresh && ArmorTakes(1, why, by);
}
bool ArmorTakes(int n, const char* why, int by) {   // true = that broke it
    g_armorTook += n;
    if (g_armorTook >= ArmorNeeds()) { BreakArmor(why, by); return true; }
    if (!selgame::BossArmorDmg()) Log("boss: the armor holds: hyper %d of %d, by rec%d (%s)", g_armorTook, ArmorNeeds(), by, why);
    return false;
}
// Would the boss block this hit? (The checks of FUN_14063A4A0 before its blocked branch; a CPU can block more, that one is a hit on the armor then.)
bool BossBlocks(uintptr_t v, uint8_t flags) {
    if ((flags & 8) || Read<uint8_t>(v + 0x2B1) || Read<int8_t>(v + 0x2B2) < 0 || Read<uint8_t>(v + 5)) return false;
    if (static_cast<uint8_t>(Read<uint8_t>(v + 0x280) - 0x12) > 1 || !reinterpret_cast<uint8_t (*)(uintptr_t)>(0x140636E80)(v)) return false;
    const uint8_t kind = flags & 0xF, stand = Read<uint8_t>(v + 0x2A9);
    const bool low = (Read<uint16_t>(v + 0x488) & 0x1000) != 0;
    return kind == 0 || (kind == 2 ? !(stand == 1 && low) : kind == 4 && (stand == 1 || low));
}
bool BossArmorHit(uintptr_t v, uintptr_t att) {   // true = the armor took it, done
    const uintptr_t st = Read<uintptr_t>(game::kStatePtr), list = Read<uintptr_t>(att + 0x1D8);
    if (!g_ffa || !g_pointFix || !BossNow() || !st || !list || v != Rec(st, selgame::kBossRec)) return false;
    if (!g_armor || Read<uint8_t>(v + 5) == 2 || (Read<uint32_t>(v + 0x56C) & 0x7000000)) return false;
    const uintptr_t atk = list + (Read<uint8_t>(v + 0x22E) & 0x7F) * 0x1C;
    const uint8_t flags = Read<uint8_t>(atk + 2);
    const int by = Read<uint8_t>(att + 0x230);
    if (by >= 6) return false;
    const uintptr_t own = Rec(st, by);
    const bool super = by != selgame::kBossRec && ((flags & 0x20) || Read<uint8_t>(own + 0x280) == 0x1D), blocks = BossBlocks(v, flags);
    if (super && !selgame::BossArmorDmg() && HyperHits(by, blocks ? "blocked hyper" : "hyper")) return false;   // (TheSplitScreenGuy 2026-12-30: blocking doesn't save the armor)
    if (blocks) return false;
    // The damage, as FUN_14063AFD0 works it out
    const int hp = Read<uint16_t>(v + game::kCharHealth), base = Read<uint8_t>(atk), carry = g_ratioCarry[selgame::kBossRec];
    int d = 0;
    if (base) {
        d = int16_t(reinterpret_cast<int (*)(uintptr_t, uintptr_t, uintptr_t, int16_t)>(0x14063CD30)(v, own, atk, int16_t(base)));
        d = RatioScale(v, int16_t(reinterpret_cast<uint32_t (*)(uintptr_t, uint32_t)>(0x140639EE0)(v, uint32_t(d)) & 0xFFFF));
    }
    if (hp - d <= 0) {
        if (!(Read<uint8_t>(atk + 0x12) & 0x20)) { g_ratioCarry[selgame::kBossRec] = carry; return false; }   // the K.O. is the game's own
        d = hp - 1;
    }
    *reinterpret_cast<uintptr_t*>(v + 0x258) = atk;
    *reinterpret_cast<uint16_t*>(v + game::kCharHealth) = uint16_t(hp - d);
    if (Read<int16_t>(v + game::kCharRedHealth) < hp - d) *reinterpret_cast<uint16_t*>(v + game::kCharRedHealth) = uint16_t(hp - d);
    *reinterpret_cast<uint16_t*>(v + 0x344) = uint16_t(hp - d);
    *reinterpret_cast<uint8_t*>(att + 0x22A) |= 0x10;
    if (Read<uint8_t>(att + 0x228) & 1) *reinterpret_cast<uint8_t*>(own + 0x22A) |= 0x10;
    *reinterpret_cast<uint8_t*>(v + 0x22C) = 0;   // no hit stop: five attackers would hold the boss still
    reinterpret_cast<void (*)(uintptr_t, uintptr_t)>(0x14063DF80)(own, atk);   // the attacker's meter
    reinterpret_cast<void (*)(uintptr_t, uintptr_t)>(0x140639C80)(v, att);     // spark + sound
    g_armorHit = g_frame;
    if (selgame::BossArmorDmg() && d > 0) ArmorTakes(d, "damage", by);
    static int logged = 0;
    if (logged++ < 40) Log("boss: armor takes a hit from rec%d: damage %d, health %d", by, d, hp - d);
    return true;
}
// Throws: FUN_1406214E0(attacker, target, box) = "can this one be grabbed now", called by the two throw checks. Never a hero of the
// same side, and not the boss while its armor is on (but in a hyper: that breaks it, BossTick).
constexpr uintptr_t kThrowBox = 0x1406214E0, kThrowFns[2][2] = {{0x140621430, 163}, {0x1406215C0, 103}};
// Grabs of a big boss (TheSplitScreenGuy 2026-12-30: "could we expand the grab boxes for the hypers in boss mode"): the game sizes the box from the
// feet up, so at 2x it is over the heads of those right in front. Tried from the normal size up to the boss's, width and height
// apart: everything between his feet and his full reach counts. A hyper also reaches 1.3 times as far, at every size.
float BigSize();
extern int g_bigRec;
uint64_t GrabReach(uintptr_t att, uintptr_t tgt, uint32_t box) {
    const auto test = reinterpret_cast<uint64_t (*)(uintptr_t, uintptr_t, uint32_t)>(kThrowBox);
    const uint64_t hit = test(att, tgt, box);
    const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
    const float size = BigSize();
    if ((hit & 0xFF) || !st || !g_ffa || (size <= 1.f && !BossNow()) || att != Rec(st, g_bigRec)) return hit;
    const bool super = Read<uint8_t>(att + 0x280) == 0x1D;
    if (size <= 1.f && !super) return hit;
    float* s = reinterpret_cast<float*>(att + 0x6C);
    const float sx = s[0], sy = s[1], farX = sx * (super ? 1.3f : 1.f);
    bool got = false;
    for (int i = 0; i <= 6 && !got; i++)
        for (int j = 0; j <= 4 && !got; j++) {
            s[0] = 1.f + (farX - 1.f) * i / 6.f; s[1] = 1.f + (sy - 1.f) * j / 4.f;
            got = (test(att, tgt, box) & 0xFF) != 0;
        }
    s[0] = sx; s[1] = sy;
    static int logged = 0;
    if (got && logged++ < 40) Log("boss size: the wider grab box got him%s", super ? " (hyper)" : "");
    return got ? 1 : 0;
}
uint64_t ThrowBox(uintptr_t att, uintptr_t tgt, uint32_t box) {
    if (g_ffa && BossNow()) {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        int a = -1, t = -1;
        for (int i = 0; st && i < 6; i++) { if (Rec(st, i) == att) a = i; if (Rec(st, i) == tgt) t = i; }
        if (a >= 0 && t >= 0 && selgame::SameSide(a, t)) return 0;
        if (a == selgame::kBossRec && t < 0) return 0;   // (HumanFacing's stand-in, 300 units away: a giant boss could reach it)
        if (t == selgame::kBossRec && g_armor) {
            if (Read<uint8_t>(att + 0x280) != 0x1D || a < 0) return 0;
            const bool byDmg = selgame::BossArmorDmg() > 0;
            if (byDmg || g_armorTook + 1 < ArmorNeeds() || g_hyperN[a] == g_hyperSeen[a]) {   // a grab hyper: it counts (by damage: as 5% of the boss's health), but gets no hold of the boss yet
                if (reinterpret_cast<uint64_t (*)(uintptr_t, uintptr_t, uint32_t)>(kThrowBox)(att, tgt, box) & 0xFF) {
                    if (!byDmg) HyperHits(a, "grab hyper");
                    else if (g_hyperN[a] != g_hyperSeen[a]) { g_hyperSeen[a] = g_hyperN[a]; ArmorTakes(7, "grab hyper", a); }
                    g_armorHit = g_frame;
                }
                return 0;
            }
        }
    }
    return GrabReach(att, tgt, box);
}
// Boss Size (settings row, TheSplitScreenGuy 2026-12-30: the sprite up to three times as big, with its hit boxes, projectiles and
// beams). Every fighter and effect object has a scale at +0x6C / +0x70: the game draws with it and multiplies all box tests by it. A
// fighter's own size is +0x34C / +0x350 (what its moves go back to), so that and the scale in force are set. Effects mostly
// copy the scale of what made them (about 800 places in the code); the ones that start with a number of their own get it multiplied. Where they start is
// NOT scaled by the game (hand height etc.), so that is done here: during the game's step (kFightStep: every fighter and effect moves) all is
// as the game has it; after it, for the hits and the drawing, each of the boss's objects is moved by (size - 1) x how far
// from its maker (+0x28) it began. That share goes to 0 as the object comes down to the floor, so what falls still lands.
// Objects made while the hits are worked out (sparks) are already in the right place.
// What a flying piece leaves behind (Jill's rockets: smoke puffs, the explosion at the end; TheSplitScreenGuy 2026-12-30) is made by the hero
// too, far from it: it gets the share of the piece it is next to, not (size - 1) x the way flown.
struct BigObj { uintptr_t o; uint64_t key; float f, s0x, s0y, off, dx, dy; bool flip, on; float x0, y0, px, py;   // x0 / y0, px / py: the game's place at first / last
                float fy = 1.f, rx = 0.f; int age = 0, life = 0; float relX = 0.f, relY = 0.f, stepX = 0.f, stepY = 0.f; bool late = false; float own = 0.f; };   // late: made at 0, not in place yet; f / fy: size put on top, width / height; rx: first way from its maker (a piece itself)
constexpr uintptr_t kFightStep = 0x1406283A0;
const uintptr_t kFightStepCalls[2] = {0x14060E514, 0x14060EF22};
BigObj g_big[256] = {};
int g_nBig = 0;
float g_bigNow = 1.f;   // the size in this game step (BigSize() reads the team table, which PointSwap changes while a hero's pieces run)
// Pieces the game puts at a new spot around the hero with every pose (Omega Red's whips, Captain America's rising burst; TheSplitScreenGuy
// 2026-12-30: "not aligned with his body"): their share is worked out again every step, not kept from where they were made.
constexpr uintptr_t kCapShield = 0x140659910;   // the shield on his arm (kind 0; others: thrown): made at the match start, before he is big
// Pieces that come from the screen's edge and aim at the opponent themselves (Felicia's friends, "Please Help Me!"; TheSplitScreenGuy
// 2026-12-30: "it looks like that one missed": she leapt 333 past Sakura): they get the size, but stay where the game has them.
constexpr uintptr_t kFelFriend = 0x1407AFAB0;
bool BigStays(uintptr_t fn) { return fn == kFelFriend; }
// Beams whose pieces hand on from one to the next, with a new number (+0x34) every step: each step looked like a new piece, and one that was
// near a missile or a hero got that one's share: holes in the beam (Mega Man, Roll), pieces too close together (Cyclops). Captain
// Commando's beam turns about him and his three friends land beside him (they came down 1000 to the left).
bool BigBeam(uintptr_t fn) {
    for (uintptr_t f : {0x1407A3C90ull, 0x1407A8DA0ull, 0x1407648A0ull, 0x140764E60ull, 0x1407566B0ull, 0x14065FFD0ull, 0x1407E6D00ull}) if (fn == f) return true;
    return false;
}
// Mega Man's and Roll's robots (Beat 0x1407A83C0 kind 0, Rush, Eddie, the drill and the plane) come from the screen's edge and glide to the hero;
// they kept the share of the edge, and the pieces made near them took it over (TheSplitScreenGuy 2026-12-30: "his head looked detached from
// the plane", "the glowy outline was offset from her body"). 0x1407A5B30: outline and armour; 48D0 / 93C0 0 - 2: parts of the giant (3 up: missiles);
// 4B10 / 51C0: what the drill and the plane are made of.
bool BigRobot(uintptr_t fn, int kind) {
    return fn == 0x1407A83C0 || fn == 0x1407A5B30 || fn == 0x1407A4B10 || fn == 0x1407A51C0 || ((fn == 0x1407A48D0 || fn == 0x1407A93C0) && kind < 3);
}
bool BigFollows(uintptr_t fn, int kind) { return BigBeam(fn) || BigRobot(fn, kind) || fn == 0x1407CA5D0 || (fn == kCapShield && kind == 0) || (fn == 0x1407517F0 && (kind == 4 || kind == 6 || kind == 8)); }
uint64_t BigKey(uintptr_t o) {
    return (Read<uint64_t>(o + 0x28) << 24) ^ Read<uint8_t>(o + 1) ^ (uint64_t(Read<uint8_t>(o + 3)) << 8) ^ (uint64_t(Read<uint16_t>(o + 0x34)) << 40);
}
int BigFind(uintptr_t o) { for (int k = 0; k < g_nBig; k++) if (g_big[k].o == o) return k; return -1; }
int g_bigRec = selgame::kBossRec;   // whose size it is (tests: debug command "big <record> <percent>", also in Hero Clash)
float g_bigTest = 0.f;
int BossObjects(uintptr_t st, uintptr_t* out, int max) {
    int n = 0;
    const uintptr_t r0 = Rec(st, 0), r6 = Rec(st, 6);
    for (int l = 0; l < 16; l++) {
        uintptr_t o = Read<uintptr_t>(st + 0x2EDE8 + l * 8);
        for (int k = 0; o && k < 300; k++, o = Read<uintptr_t>(o + 0x10)) {
            if ((o >= r0 && o < r6) || Read<uint8_t>(o + 0x230) != g_bigRec) continue;
            if (g_bigRec == 0 && !Read<uintptr_t>(o + 0x28)) continue;   // (tests with 1P: what nobody owns has owner 0 too)
            bool have = false;
            for (int j = 0; j < n && !have; j++) have = out[j] == o;
            if (!have && n < max) out[n++] = o;
        }
    }
    return n;
}
// SonSon as the great ape (her POW hyper; TheSplitScreenGuy 2026-12-30: "actually smaller than her at 3 times the size"): the game grows
// her from 0.5 to 1.0 (height 1.02, never exactly 1) with fixed numbers and back again. While she is the ape, the game keeps its own
// number during its step and the boss's size goes on top after it.
bool g_ape = false; float g_apeOwn[2] = {1.f, 1.f}; int g_apeIdle = 0;
void ApeBefore(uintptr_t r) {
    if (!g_ape) return;
    *reinterpret_cast<float*>(r + 0x6C) = g_apeOwn[0]; *reinterpret_cast<float*>(r + 0x70) = g_apeOwn[1];
}
bool ApeAfter(uintptr_t r, float size) {   // true: the size is on
    float* s = reinterpret_cast<float*>(r + 0x6C);
    const bool pow = Read<uint8_t>(r + 1) == 20 && Read<uint8_t>(r + 0x280) == 0x1D;
    if (!g_ape) {
        if (!pow || !(s[0] >= 0.45f && s[0] < 0.999f) || s[0] != Read<float>(r + 0x378)) return false;
        g_ape = true; g_apeOwn[0] = s[0]; g_apeOwn[1] = s[1]; g_apeIdle = 0;
        static int told = 0; if (told++ < 10) Log("boss size: SonSon turns into the ape");
    }
    g_apeIdle = pow ? 0 : g_apeIdle + 1;
    if (Read<uint8_t>(r + 1) != 20 || (s[0] == 1.f && g_apeOwn[0] < 0.6f) || (size != 1.f && s[0] == size) || g_apeIdle > 10) {   // herself again
        if (g_apeIdle > 10 && s[0] == g_apeOwn[0]) s[0] = s[1] = 1.f;
        g_ape = false;
        static int told = 0; if (told++ < 10) Log("boss size: SonSon is herself again (%s)", g_apeIdle > 10 ? "cut short" : "done");
        return false;
    }
    g_apeOwn[0] = s[0]; g_apeOwn[1] = s[1];
    s[0] *= size; s[1] *= size;
    return true;
}
// The King Servbot (Tron's hyper; TheSplitScreenGuy 2026-12-30: "it'd be funny if you made that one big too, like even bigger"): her Servbot
// grows from 1 to a fixed 2. He gets the boss's size, and as the King half as much again.
constexpr uintptr_t kServbot = 0x14065C080;
float ServbotSize(uintptr_t o, float size, float& own) {   // own: his size in the game's numbers a step ago (0 = new)
    float* s = reinterpret_cast<float*>(o + 0x6C);
    const uint8_t step = Read<uint8_t>(o + 7);
    const float was = own, now = s[0];
    // New, he copies hers. Told by the jump: at boss size 2 the King's own 2 looks the same, and he shrank as he began to swing
    // (TheSplitScreenGuy 2026-12-30: "grows big for a second and then goes back to his regular size").
    if (size != 1.f && s[0] == size && (was == 0.f || (s[0] - was > 0.3f && (step < 0x29 || step > 0x2B)))) s[0] = s[1] = 1.f;
    own = s[0];
    static uint32_t last = 0; static int said = 0;
    const uint32_t at = uint32_t(Read<uint8_t>(o + 6)) << 8 | step;
    if ((at != last || std::fabs(now - was) > 0.3f) && (now > 1.01f || was > 1.01f) && said < 60) { last = at; said++; Log("boss size: Servbot step %02X/%02X, own size %.2f (was %.2f) -> %.2f", at >> 8, step, now, was, own); }
    return size * (1.f + 0.5f * (std::max)(0.f, (std::min)(1.f, s[0] - 1.f)));
}
void BigRecord(uintptr_t r, float size) {   // the boss's own size, where the game has the normal one
    float* s = reinterpret_cast<float*>(r + 0x6C), *own = reinterpret_cast<float*>(r + 0x34C);
    if (own[0] == 1.f && own[1] == 1.f) own[0] = own[1] = size;
    if (s[0] == 1.f && s[1] == 1.f) s[0] = s[1] = size;
}
void BigBefore(uintptr_t st, float size) {   // back to the game's own places
    uintptr_t obj[256];
    const int n = BossObjects(st, obj, 256);
    for (int i = 0; i < g_nBig; i++) g_big[i].on = false;
    for (int i = 0; i < n; i++) {
        const uintptr_t o = obj[i];
        int k = BigFind(o);
        const uint64_t key = BigKey(o);
        if (k >= 0 && g_big[k].key == key) {
            BigObj& b = g_big[k];
            *reinterpret_cast<float*>(o + 0x50) -= b.dx; *reinterpret_cast<float*>(o + 0x54) -= b.dy;
            if (b.f != 1.f) *reinterpret_cast<float*>(o + 0x6C) /= b.f;
            if (b.fy != 1.f) *reinterpret_cast<float*>(o + 0x70) /= b.fy;
            b.on = true;
            continue;
        }
        if (k < 0) { if (g_nBig >= 256) continue; k = g_nBig++; }
        const float px = Read<float>(o + 0x50), py = Read<float>(o + 0x54);
        g_big[k] = {o, key, 1.f, 0.f, 0.f, 0.f, 0.f, 0.f, Read<uint16_t>(o + 0x174) != 0, true, px, py, px, py};   // (made during the hits: in place already)
    }
    int m = 0;   // gone ones out
    for (int i = 0; i < g_nBig; i++) if (g_big[i].on) g_big[m++] = g_big[i];
    g_nBig = m;
    BigRecord(Rec(st, g_bigRec), size);
    ApeBefore(Rec(st, g_bigRec));
}
void BigAfter(uintptr_t st, float size) {
    const uintptr_t boss = Rec(st, g_bigRec);
    if (!ApeAfter(boss, size)) BigRecord(boss, size);
    uintptr_t obj[256];
    const int n = BossObjects(st, obj, 256);
    const float floor = Read<float>(boss + 0x574);
    static int logged = 0; static uint64_t logAt = 0;
    if (g_frame - logAt > 1800) { logAt = g_frame; logged = 0; }   // (a few a while)
    // two rounds: an object made by another one needs its maker's share first
    for (int round = 0; round < 2; round++)
        for (int i = 0; i < n; i++) {
            const uintptr_t o = obj[i], by = Read<uintptr_t>(o + 0x28);
            const uint64_t key = BigKey(o);
            int k = BigFind(o);
            if (k >= 0 && g_big[k].key == key) continue;
            const int m = by && by != boss ? BigFind(by) : -1;
            bool mine = by == boss;
            for (int j = 0; j < n && !mine; j++) mine = obj[j] == by;
            if (round == 0 && mine && by != boss && m < 0) continue;
            if (k < 0) { if (g_nBig >= 256) continue; k = g_nBig++; }
            BigObj& b = g_big[k];
            const float gx = Read<float>(o + 0x50), gy = Read<float>(o + 0x54);
            int fly = -1;   // the flying piece it was left by
            if (m < 0)
                for (int j = 0; j < g_nBig; j++) {
                    const BigObj& q = g_big[j];
                    if (j != k && q.o != o && std::fabs(q.px - q.x0) + std::fabs(q.py - q.y0) > 40.f && std::fabs(q.px - gx) < 60.f && std::fabs(q.py - gy) < 60.f &&
                        (fly < 0 || std::fabs(q.px - gx) + std::fabs(q.py - gy) < std::fabs(g_big[fly].px - gx) + std::fabs(g_big[fly].py - gy))) fly = j;
                }
            const float fx = fly >= 0 ? g_big[fly].dx : 0.f, fy = fly >= 0 ? g_big[fly].s0y : 0.f;
            b = {o, key, 1.f, 0.f, 0.f, 0.f, 0.f, 0.f, Read<uint16_t>(o + 0x174) != 0, true, gx, gy, gx, gy};
            const float sx = Read<float>(o + 0x6C);
            const uint8_t layer = Read<uint8_t>(o + 3);
            // width and height apart (Ryu's Shinku Hadoken: the height comes from him, the width is its own 1.01); a piece that has its maker's
            // size gets what its maker got
            auto extra = [&](int at, float makers) {
                const float v = Read<float>(o + at), mv = Read<float>((mine ? by : boss) + at);
                if (v == 1.f) return size;
                if (layer == 11) return 1.f;
                if (std::fabs(v - mv) <= 0.06f * std::fabs(mv)) return makers;
                return std::fabs(v - size) > size * 0.06f && v < size ? size : 1.f;
            };
            b.f = extra(0x6C, m >= 0 ? g_big[m].f : 1.f);
            b.fy = extra(0x70, m >= 0 ? g_big[m].fy : 1.f);
            // the upper half of the zombie's light beam (Jill): always 18 times as high, whatever her size, so it hung in the air
            if (Read<uintptr_t>(o + 0x18) == 0x140782290 && Read<uint8_t>(o + 0x34) == 0x12 && Read<float>(o + 0x70) == 18.f) b.fy = size;
            if (const float w = Read<float>(o + 0x6C), v = Read<float>(o + 0x70); w > 0.f && v > w * 1.5f) {   // (tests: others like it)
                static int told = 0;
                if (told++ < 40) Log("boss size: tall piece fn %09llX kind %d/%d/%d, scale %.2f x %.2f, put on top %.1f x %.1f", static_cast<unsigned long long>(Read<uintptr_t>(o + 0x18)), Read<uint8_t>(o + 1), Read<uint8_t>(o + 0x34), Read<uint8_t>(o + 0x35), w, v, b.f, b.fy);
            }
            if (BigStays(Read<uintptr_t>(o + 0x18))) {}
            else if (fly >= 0 && layer != 11) { b.s0x = fx; b.s0y = fy; b.off = gy - floor; }
            else if (mine && layer != 11) {   // (layer 11: bits that come with the scale and place worked out)
                const float rx = Read<float>(o + 0x50) - Read<float>(by + 0x50), ry = Read<float>(o + 0x54) - Read<float>(by + 0x54);
                bool onHero = false;   // placed right on one of the others: that is where it belongs
                for (int h = 0; h < 6 && !onHero; h++)
                    onHero = h != g_bigRec && Read<uint8_t>(Rec(st, h)) && std::fabs(rx) > 40.f &&
                             std::fabs(Read<float>(Rec(st, h) + 0x50) - Read<float>(o + 0x50)) < 4.f && std::fabs(Read<float>(Rec(st, h) + 0x54) - Read<float>(o + 0x54)) < 160.f;
                if (!onHero && std::fabs(rx) < 1500.f && std::fabs(ry) < 800.f) {   // (a beam: some 16 pieces in a row, 70 apart)
                    b.s0x = rx * (size - 1.f); b.s0y = ry * (size - 1.f);
                }
                if (m >= 0) { b.s0x += g_big[m].s0x; b.s0y += g_big[m].s0y; b.rx = rx; }
                b.off = Read<float>(o + 0x54) - floor;
                if (by == boss && ry > 0.f && ry < b.off) b.off = ry;
                b.late = gx == 0.f && std::fabs(rx) > 1.f;
            }
            if (logged < 40) { logged++; Log("boss size: object %d/%d/%d layer %d, scale %.2f x %.1f, moved %.0f %.0f%s, fn %09llX", Read<uint8_t>(o + 1), Read<uint8_t>(o + 0x34), Read<uint8_t>(o + 0x35), layer, sx, b.f, b.s0x, b.s0y, b.late ? " (made at 0)" : "", static_cast<unsigned long long>(Read<uintptr_t>(o + 0x18))); }
        }
    for (int i = 0; i < n; i++) {
        const int k = BigFind(obj[i]);
        if (k >= 0) { g_big[k].px = Read<float>(obj[i] + 0x50); g_big[k].py = Read<float>(obj[i] + 0x54); }
    }
    for (int i = 0; i < n; i++) {
        const uintptr_t o = obj[i];
        const int k = BigFind(o);
        if (k < 0) continue;
        BigObj& b = g_big[k];
        // A beam's pieces (Shinku Hadoken, Messatsu Gou Hadou): laid out the wrong way round in their first step, then to the other side
        // of the head. Without this the beam stayed one short block (TheSplitScreenGuy 2026-12-30: "it got cut off").
        // Made at 0 and put in its place a step later (the explosion of Captain America's Final Justice; TheSplitScreenGuy 2026-12-30: "offset
        // from where he landed", by as much as he was from the stage's middle): the share is worked out when it is there.
        // (Jill's giant zombie waits there, unseen, for some 70 steps; the two halves of its light beam were 275 apart)
        const bool wait = b.late && (b.age < 4 || !Read<uint8_t>(o + 0x170) || b.px != 0.f);
        if (wait) {
            if (b.px != 0.f) {
                const uintptr_t by = Read<uintptr_t>(o + 0x28);
                const int m = by && by != boss ? BigFind(by) : -1;
                b.s0x = (b.px - (m >= 0 ? g_big[m].px : Read<float>(boss + 0x50))) * (size - 1.f) + (m >= 0 ? g_big[m].s0x : 0.f);
                b.s0y = (b.py - (m >= 0 ? g_big[m].py : Read<float>(boss + 0x54))) * (size - 1.f) + (m >= 0 ? g_big[m].s0y : 0.f);
                b.off = b.py - floor;
                b.flip = Read<uint16_t>(o + 0x174) != 0;
                b.late = false;
                static int told = 0;
                if (told++ < 40) Log("boss size: fn %09llX in place after %d steps, moved %.0f %.0f", static_cast<unsigned long long>(Read<uintptr_t>(o + 0x18)), b.age, b.s0x, b.s0y);
            }
        }
        if (b.age < 4) {
            b.age++;
            const int m = std::fabs(b.rx) > 20.f ? BigFind(Read<uintptr_t>(o + 0x28)) : -1;
            const float now = m >= 0 ? b.px - g_big[m].px : 0.f;
            if (m >= 0 && std::fabs(now + b.rx) < 4.f) { b.s0x += (now - b.rx) * (size - 1.f); b.rx = now; }
        }
        if (BigFollows(Read<uintptr_t>(o + 0x18), Read<uint8_t>(o + 0x34))) {
            const uintptr_t by = Read<uintptr_t>(o + 0x28);
            const int m = by && by != boss ? BigFind(by) : -1;
            const float mx = m >= 0 ? g_big[m].px : Read<float>(boss + 0x50), my = m >= 0 ? g_big[m].py : Read<float>(boss + 0x54);
            b.s0x = (b.px - mx) * (size - 1.f) + (m >= 0 ? g_big[m].dx : 0.f);
            b.s0y = (b.py - my) * (size - 1.f) + (m >= 0 ? g_big[m].dy : 0.f);
            b.flip = Read<uint16_t>(o + 0x174) != 0;
            b.off = 0.f;
        }
        // A piece the hero keeps all match (Captain America's shield at his side: it stayed small) was there before he was big, or
        // is put back to normal size later: size on top while it is at 1, none once it copies his again.
        const uintptr_t fn = Read<uintptr_t>(o + 0x18);
        if (((fn >= 0x140750000 && fn < 0x140800000) || fn == kCapShield) && Read<uint8_t>(o + 3) != 11)
            for (int d = 0; d < 2; d++) {
                float& f = d ? b.fy : b.f;
                const float v = Read<float>(o + (d ? 0x70 : 0x6C));
                if (f == 1.f && v == 1.f) f = size;
                else if (f != 1.f && v == size) f = 1.f;
            }
        if (fn == kServbot) b.f = b.fy = ServbotSize(o, size, b.own);
        else if (fn == 0x14078DDC0) b.f = b.fy = size;   // (the ape's glow: her size in the game's numbers + 0.3)
        const float h = b.py - floor;
        const float share = b.s0y > 0.f && b.off > 1.f ? (std::max)(0.f, (std::min)(1.f, h / b.off)) : 1.f;
        b.dx = (Read<uint16_t>(o + 0x174) != 0) != b.flip ? -b.s0x : b.s0x;   // (turned round since: on the other side of its maker)
        b.dy = b.s0y * share;
        if (b.late && wait) b.dx = b.dy = 0.f;
        *reinterpret_cast<float*>(o + 0x50) += b.dx; *reinterpret_cast<float*>(o + 0x54) += b.dy;
        if (b.f != 1.f) *reinterpret_cast<float*>(o + 0x6C) *= b.f;
        if (b.fy != 1.f) *reinterpret_cast<float*>(o + 0x70) *= b.fy;
    }
}
// Tests (party.ini [debug] bigTrace=1): what the game does with each of the boss's pieces: its first 8 steps, then every 6th up to 90.
void BigTrace(uintptr_t st) {
    static int on = -1;
    if (on < 0) on = !input::IniPath().empty() && GetPrivateProfileIntW(L"debug", L"bigTrace", 0, input::IniPath().c_str());
    if (!on) return;
    const uintptr_t boss = Rec(st, g_bigRec);
    static uint64_t shieldAt = 0;
    if (Read<uint8_t>(boss + 1) == 11 && g_frame - shieldAt > 90) {   // every shield there is, whoever's
        shieldAt = g_frame;
        for (int l = 0; l < 16; l++) {
            uintptr_t o = Read<uintptr_t>(st + 0x2EDE8 + l * 8);
            for (int k = 0; o && k < 300; k++, o = Read<uintptr_t>(o + 0x10)) {
                const uintptr_t fn = Read<uintptr_t>(o + 0x18);
                if (Read<uint8_t>(o + 1) == 11 && Read<uint8_t>(o + 0x170) && fn >= 0x140750000 && fn < 0x140758000)
                    Log("big shield: %05X fn %09llX kind %d/%d list %d owner %d state %d/%d | %.0f %.0f scale %.2f %.2f, in the list %d x %.1f | from %05X, hero %05X %.0f %.0f", unsigned(o & 0xFFFFF), static_cast<unsigned long long>(fn), Read<uint8_t>(o + 0x34), Read<uint8_t>(o + 0x35), l,
                        Read<uint8_t>(o + 0x230), Read<uint8_t>(o + 4), Read<uint8_t>(o + 5), Read<float>(o + 0x50), Read<float>(o + 0x54), Read<float>(o + 0x6C), Read<float>(o + 0x70), BigFind(o), BigFind(o) >= 0 ? g_big[BigFind(o)].f : 0.f,
                        unsigned(Read<uintptr_t>(o + 0x28) & 0xFFFFF), unsigned(boss & 0xFFFFF), Read<float>(boss + 0x50), Read<float>(boss + 0x54));
            }
        }
    }
    for (int k = 0; k < g_nBig; k++) {
        const uintptr_t o = g_big[k].o, by = Read<uintptr_t>(o + 0x28), fn = Read<uintptr_t>(o + 0x18);
        const int life = g_big[k].life++;
        {   // a piece that jumps to another spot around its maker (not flying evenly): one BigFollows should know
            BigObj& b = g_big[k];
            const int by1 = by == boss ? -1 : BigFind(by);
            const float x = b.px - (by1 >= 0 ? g_big[by1].px : Read<float>(boss + 0x50)), y = b.py - (by1 >= 0 ? g_big[by1].py : Read<float>(boss + 0x54));
            const float sx = x - b.relX, sy = y - b.relY;
            static uint32_t seen[200]; static int nSeen = 0;
            const uint32_t id = uint32_t(fn & 0xFFFFFF) << 8 | Read<uint8_t>(o + 0x34);
            if (life > 0 && Read<uint8_t>(o + 0x170) && std::fabs(sx - b.stepX) + std::fabs(sy - b.stepY) > 24.f && std::fabs(sx) + std::fabs(sy) > 24.f && nSeen < 200) {
                bool have = false;
                for (int j = 0; j < nSeen && !have; j++) have = seen[j] == id;
                if (!have) {
                    seen[nSeen++] = id;
                    Log("big jump: fn %09llX kind %d/%d/%d layer %d, step %d: from %.0f %.0f to %.0f %.0f around %s, share %.0f %.0f%s", static_cast<unsigned long long>(fn), Read<uint8_t>(o + 1),
                        Read<uint8_t>(o + 0x34), Read<uint8_t>(o + 0x35), Read<uint8_t>(o + 3), life, b.relX, b.relY, x, y, by1 >= 0 ? "a piece" : "the hero", b.dx, b.dy, BigFollows(fn, Read<uint8_t>(o + 0x34)) ? " (follows)" : "");
                }
            }
            b.relX = x; b.relY = y; b.stepX = sx; b.stepY = sy;
            static uint32_t tiny[100]; static int nTiny = 0;   // and one that stays at normal size
            if (life == 20 && Read<uint8_t>(o + 0x170) && Read<uint8_t>(o + 3) != 11 && Read<float>(o + 0x6C) < 1.05f && Read<float>(o + 0x6C) > 0.95f && nTiny < 100) {
                bool have = false;
                for (int j = 0; j < nTiny && !have; j++) have = tiny[j] == id;
                if (!have) { tiny[nTiny++] = id; Log("big small: fn %09llX kind %d/%d/%d layer %d stays at size %.2f, %.0f %.0f from its maker, hero %d", static_cast<unsigned long long>(fn), Read<uint8_t>(o + 1), Read<uint8_t>(o + 0x34), Read<uint8_t>(o + 0x35), Read<uint8_t>(o + 3), Read<float>(o + 0x6C), x, y, Read<uint8_t>(boss + 1)); }
            }
        }
        if (life > 90 || (life >= 8 && life % 6) || (fn < 0x140750000 || fn >= 0x140800000)) continue;   // (heroes' own pieces only)
        const int m = by == boss ? -1 : BigFind(by);
        const float hx = Read<float>(boss + 0x50), hy = Read<float>(boss + 0x54);
        Log("big trace %3d: %05X fn %09llX kind %d/%d/%d layer %d by %05X | from the hero %.0f %.0f, moved %.0f %.0f | scale %.2f %.2f (x %.1f) dir %d/%d state %d/%d%s | hero %.0f %.0f",
            life, unsigned(o & 0xFFFFF), static_cast<unsigned long long>(fn), Read<uint8_t>(o + 1), Read<uint8_t>(o + 0x34), Read<uint8_t>(o + 0x35), Read<uint8_t>(o + 3), by == boss ? 0u : unsigned(by & 0xFFFFF),
            g_big[k].px - hx, g_big[k].py - hy, g_big[k].dx, g_big[k].dy, Read<float>(o + 0x6C), Read<float>(o + 0x70), g_big[k].f, Read<uint16_t>(o + 0x174), Read<uint16_t>(boss + 0x174), Read<uint8_t>(o + 4), Read<uint8_t>(o + 5), m >= 0 ? " (piece's)" : "", hx, hy);
    }
}
// The game's explosions (0x1407491D0: Jill's rockets, Captain America's landing and some 50 more) are made at a place given, with a size of
// their own and no owner: from a big boss's piece they were at the spot of the normal-sized one, below the rocket, and small (TheSplitScreenGuy
// 2026-12-30: "that explosion effect, it was like offset"). They get the piece's share and the boss's size.
constexpr uintptr_t kExplode = 0x1407491D0;
constexpr uint8_t kExplodePrologue[20] = {0x48, 0x8B, 0xC4, 0x53, 0x55, 0x41, 0x56, 0x48, 0x81, 0xEC, 0xC0, 0x00, 0x00, 0x00, 0x4C, 0x8B, 0xF2, 0x48, 0x8B, 0xE9};
using ExplodeFn = void (*)(uintptr_t, float*, uint8_t, uint16_t);
ExplodeFn g_explodeOrig = nullptr;
int ExplodeList(uintptr_t st, uintptr_t* out, int max) {   // what is in the two lists they go to
    int n = 0;
    for (int l : {5, 7}) {
        uintptr_t o = Read<uintptr_t>(st + 0x2EDE8 + l * 8);
        for (int k = 0; o && k < 300 && n < max; k++, o = Read<uintptr_t>(o + 0x10)) out[n++] = o;
    }
    return n;
}
void Explode(uintptr_t from, float* at, uint8_t count, uint16_t flags) {
    const uintptr_t st = g_bigNow > 1.f && g_ffa ? Read<uintptr_t>(game::kStatePtr) : 0;
    const uintptr_t boss = st ? Rec(st, g_bigRec) : 0;
    const int k = st && from != boss ? BigFind(from) : -1;
    if (!st || (from != boss && k < 0)) { g_explodeOrig(from, at, count, flags); return; }
    static uintptr_t was[600], now[600];
    const int nWas = ExplodeList(st, was, 600);
    const float dx = k >= 0 ? g_big[k].dx : 0.f, dy = k >= 0 ? g_big[k].dy : 0.f;
    float* own = reinterpret_cast<float*>(from + 0x50);
    const bool apart = at != own;   // (some give the piece's own place itself)
    own[0] += dx; own[1] += dy;
    if (apart) { at[0] += dx; at[1] += dy; }
    g_explodeOrig(from, at, count, flags);
    own[0] -= dx; own[1] -= dy;
    if (apart) { at[0] -= dx; at[1] -= dy; }
    int made = 0;
    for (int i = 0, n = ExplodeList(st, now, 600); i < n; i++) {
        bool had = false;
        for (int j = 0; j < nWas && !had; j++) had = was[j] == now[i];
        if (had) continue;
        for (int d : {0x6C, 0x70, 0x74}) *reinterpret_cast<float*>(now[i] + d) *= g_bigNow;
        made++;
    }
    static int told = 0;
    if (told++ < 20) Log("boss size: explosion of hero %d's piece %09llX moved %.0f %.0f, %d parts x %.2f", Read<uint8_t>(boss + 1), k >= 0 ? static_cast<unsigned long long>(Read<uintptr_t>(from + 0x18)) : 0ull, dx, dy, made, g_bigNow);
}
float BigSize() { return g_ffa && InMatch() && g_bigTest > 0.f ? g_bigTest : g_ffa && BossNow() && InMatch() ? selgame::BossSize() : 1.f; }
void BigTest(int rec, float size) {   // (the one before gets its own size back)
    const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
    if (st && g_nBig) {   // its pieces too (Captain America's shield stayed big on him)
        uintptr_t obj[256];
        const float was = Read<float>(Rec(st, g_bigRec) + 0x34C);
        for (int i = 0, n = BossObjects(st, obj, 256); i < n; i++) {
            const int k = BigFind(obj[i]);
            if (k < 0 || g_big[k].key != BigKey(obj[i])) continue;
            const BigObj& b = g_big[k];
            *reinterpret_cast<float*>(obj[i] + 0x50) -= b.dx; *reinterpret_cast<float*>(obj[i] + 0x54) -= b.dy;
            for (int d = 0; d < 2; d++) {
                float& s = *reinterpret_cast<float*>(obj[i] + (d ? 0x70 : 0x6C));
                s /= d ? b.fy : b.f;
                if (was > 1.f && s == was) s = 1.f;
            }
        }
    }
    if (st) for (int k : {0x6C, 0x70, 0x34C, 0x350}) *reinterpret_cast<float*>(Rec(st, g_bigRec) + k) = 1.f;
    g_nBig = 0;
    g_ape = false;
    g_bigRec = rec;
    g_bigTest = size;
}
// Boss Blocking: record +0x2A0 is the game's own "can't block" timer (FUN_140636E80 and the guard poses check it, the fighter's update
// counts it down), so it is kept running for as long as the boss may not block.
void BossGuard() {
    if (!g_ffa || !BossNow() || !InMatch()) return;
    const int b = selgame::BossBlocking();
    if (b == 2 || (b == 1 && !g_armor)) return;
    if (const uintptr_t st = Read<uintptr_t>(game::kStatePtr)) *reinterpret_cast<uint8_t*>(Rec(st, selgame::kBossRec) + 0x2A0) = 3;
}
// Boss Meter: what the boss's gauge grew by since the last frame is added again (x - 1) times. 144 = one level, 5 levels.
void BossGauge() {
    static int last = -1;
    const int x = selgame::BossMeter();
    Meter& m = g_meter[selgame::kBossRec];
    if (!g_meterOn || x <= 100) { last = -1; return; }
    int now = m.lv * 144 + m.gauge;
    static int carry = 0, logged = 0;
    if (last >= 0 && now > last && now - last < 144 && now < 5 * 144) {
        const int all = (now - last) * (x - 100) + carry;
        carry = all % 100;
        const int was = now;
        now = (std::min)(5 * 144, now + all / 100);
        m.lv = uint8_t(now / 144);
        m.gauge = uint16_t(now % 144);
        if (logged++ < 12) Log("boss: meter +%d -> +%d (level %d, gauge %d)", was - last, now - last, m.lv, m.gauge);
    }
    last = now;
}
// Mega Man's giant beam: the game shows its white middle on one step and its two blue edges on the next (script steps 0/1, 2/3, 4/5), which
// passes for one beam at normal size; at boss size it "looks like it's cut in 2 pieces" (TheSplitScreenGuy 2026-12-30). There both are drawn
// on every step: the tiles of the other picture are built too (kTiles, right after the piece's own) and put on the screen with it.
constexpr uintptr_t kTiles = 0x140612430, kTileDraw = 0x1406129F0;   // (object): decompresses the tiles of its picture / puts them on the screen
const uintptr_t kTilesCalls[1] = {0x14061E5A0};                      // effects and projectiles
const uintptr_t kTileDrawCalls[2] = {0x140621188, 0x14062137B};
constexpr uintptr_t kMegaBeam = 0x1407A3C90;
struct BeamHalf { uintptr_t o; uint32_t pic; int first; };           // pic: the other picture (+0x188), first: its first tile (+0x120)
BeamHalf g_half[64] = {};
int g_nHalf = 0;
uint64_t g_halfFrame = 0;
uint32_t BeamOther(uintptr_t o) {   // the picture of the neighbour step (n ^ 1)
    const uintptr_t at = Read<uintptr_t>(o + 0x198), base = Read<uintptr_t>(o + 0x1C0);
    const uintptr_t group = base + Read<uint32_t>(base + Read<uint16_t>(o + 0x176) + Read<uint8_t>(o + 0x1A1) * 4);
    const uintptr_t first = base + Read<uint32_t>(group + Read<uint8_t>(o + 0x1A0) * 4);
    if (at < first || at >= first + 6 * 0x14 || (at - first) % 0x14) return 0xFFFFFFFF;
    return Read<uint32_t>((((at - first) / 0x14) & 1 ? at - 0x14 : at + 0x14) + 4);
}
uint32_t BeamTiles(uintptr_t o) {
    const uint32_t n = reinterpret_cast<uint32_t (*)(uintptr_t)>(kTiles)(o);
    if (g_bigNow <= 1.f || Read<uintptr_t>(o + 0x18) != kMegaBeam || int(n) < 0 || Read<uint8_t>(o + 0x230) != g_bigRec) return n;
    const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
    if (g_halfFrame != g_frame) { g_halfFrame = g_frame; g_nHalf = 0; }
    int& used = *reinterpret_cast<int*>(st + 0x32BF0);               // of 0x180 tiles in a picture: some stay free for what comes after
    const uint32_t pic = BeamOther(o), own = Read<uint32_t>(o + 0x188);
    static int said = 0;
    if (said < 3 && g_nHalf == 0) { said++; Log("boss size: beam piece kind %d, picture %X + %X, tiles used %d", Read<uint8_t>(o + 0x34), own, pic, used); }
    if (g_nHalf >= 64 || pic == 0xFFFFFFFF) return n;
    if (pic & 0x8000) {   // a picture built once at the match start (all of this beam's are): nothing to build, only to draw
        int k = 0;
        while (k < g_nHalf && g_half[k].o != o) k++;
        if (k == g_nHalf) g_nHalf++;
        g_half[k] = {o, pic, Read<int>(o + 0x120)};
        return n;
    }
    if (used > 0x150) return n;
    const int usedWas = used, firstWas = Read<int>(o + 0x120);
    const uintptr_t outWas = Read<uintptr_t>(st + 0x339F8);
    *reinterpret_cast<uint32_t*>(o + 0x188) = pic;
    const uint32_t m = reinterpret_cast<uint32_t (*)(uintptr_t)>(kTiles)(o);
    if (int(m) < 0) { used = usedWas; *reinterpret_cast<uintptr_t*>(st + 0x339F8) = outWas; }
    else {   // (two game steps in one frame: the newer tiles count)
        int k = 0;
        while (k < g_nHalf && g_half[k].o != o) k++;
        if (k == g_nHalf) g_nHalf++;
        g_half[k] = {o, pic, Read<int>(o + 0x120)};
    }
    *reinterpret_cast<uint32_t*>(o + 0x188) = own;
    *reinterpret_cast<int*>(o + 0x120) = firstWas;
    static int most = 0;
    if (used > most + 15) { most = used; Log("boss size: beam in one piece, %d halves added, %d of 384 tiles used", g_nHalf, used); }
    return int(m) < 0 ? n : m;
}
int BeamDraw(uintptr_t o) {
    int n = reinterpret_cast<int (*)(uintptr_t)>(kTileDraw)(o);
    if (g_halfFrame != g_frame || !g_nHalf) return n;
    for (int k = 0; k < g_nHalf; k++) {
        if (g_half[k].o != o) continue;
        const uint32_t own = Read<uint32_t>(o + 0x188);
        const int first = Read<int>(o + 0x120);
        *reinterpret_cast<uint32_t*>(o + 0x188) = g_half[k].pic;
        *reinterpret_cast<int*>(o + 0x120) = g_half[k].first;
        const int more = reinterpret_cast<int (*)(uintptr_t)>(kTileDraw)(o);
        if (more > 0) n += more;
        *reinterpret_cast<uint32_t*>(o + 0x188) = own;
        *reinterpret_cast<int*>(o + 0x120) = first;
        break;
    }
    return n;
}
void FightStep() {   // (in place of the game's call: once per game step, before the hits and the drawing)
    const float size = BigSize();
    const uintptr_t st = size > 1.f ? Read<uintptr_t>(game::kStatePtr) : 0;
    if (!st) { g_nBig = 0; g_ape = false; }
    g_bigNow = size;
    __try { BossGuard(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (st) __try { BigBefore(st, size); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    reinterpret_cast<void (*)()>(kFightStep)();
    if (st) __try { BigAfter(st, size); BigTrace(st); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void BossTick() {   // once a frame
    static uint64_t last = 0;
    if (last == g_frame) return;
    last = g_frame;
    if (g_ffa && BossNow() && InMatch()) {   // the armor on the sprite: a glint while it is up, glass that bursts off when it breaks (no cracks on the sprite: TheSplitScreenGuy 2026-12-30, the crystal shows the state)
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        const uint16_t hp = st ? Read<uint16_t>(Rec(st, selgame::kBossRec) + game::kCharHealth) : 0;
        uint32_t rgb = kArmorBlue;
        if (st) skins::ArmorColor(selgame::kBossRec, Read<uint8_t>(Rec(st, selgame::kBossRec) + 1), &rgb);
        static int testRgb = -2;   // tests / films: party.ini [debug] bossArmorRgb = RRGGBB
        if (testRgb == -2) { wchar_t t[16] = {}; if (!input::IniPath().empty()) GetPrivateProfileStringW(L"debug", L"bossArmorRgb", L"", t, 16, input::IniPath().c_str()); testRgb = t[0] ? int(wcstoul(t, nullptr, 16) & 0xFFFFFF) : -1; }
        if (testRgb >= 0) rgb = uint32_t(testRgb);
        g_armorRgb = rgb;
        static uint64_t backAt = 0; static bool was = true;
        if (g_armor && !was) backAt = g_frame;
        was = g_armor;
        const float since = float(g_armorFull - g_armorLeft);
        // Broken: the sprite lights up for kCrackRun frames, then the pane bursts off (glassfx); after that it is as usual
        constexpr float kCrackRun = 9.f;
        static bool burst = false;
        const bool fx = selgame::ArmorFx();   // off: the plain sprite, only the crystal on the card shows the state
        if (!fx) { burst = true; glassfx::Clear(); }
        else if (g_armor || since < kCrackRun) burst = false;
        else if (!burst) {
            static float rects[4 * 512];
            const uintptr_t r = Rec(st, selgame::kBossRec);
            int n = st ? atmos::BossTiles(rects, 512) : 0;
            if (n) {   // only the boss itself: the tiles that hang together with the one nearest to it (Servbot's helpers are drawn from its bank too)
                const float bx = Read<float>(r + 0x50), by = Read<float>(r + 0x54);
                static bool in[512]; static int todo[512];
                int near0 = 0, t = 0;
                float best = 1e18f;
                for (int i = 0; i < n; i++) {
                    const float* q = rects + i * 4, dx = (q[0] + q[2]) / 2 - bx, dy = (q[1] + q[3]) / 2 - by, d = dx * dx + dy * dy;
                    in[i] = false;
                    if (d < best) { best = d; near0 = i; }
                }
                in[near0] = true;
                todo[t++] = near0;
                while (t) {
                    const float* a = rects + todo[--t] * 4;
                    for (int i = 0; i < n; i++) {
                        const float* q = rects + i * 4;
                        if (!in[i] && q[0] <= a[2] + 3 && q[2] >= a[0] - 3 && q[1] <= a[3] + 3 && q[3] >= a[1] - 3) { in[i] = true; todo[t++] = i; }
                    }
                }
                int w = 0;
                for (int i = 0; i < n; i++) if (in[i]) { memmove(rects + w * 4, rects + i * 4, 16); w++; }
                n = w;
            }
            burst = n > 0 || since > kCrackRun + 45.f;   // (not drawn in this frame, e.g. behind a hyper's flash: the next one)
            if (n) glassfx::Burst(rects, n, Read<float>(r + 0x574), selgame::BossSize(), rgb);
            if (burst) Log("boss: the armor shatters: %d pieces from %d tiles", glassfx::Count(), n);
        }
        const float hit = g_armorHit && g_frame - g_armorHit < 8 ? 0.45f * (1.f - (g_frame - g_armorHit) / 8.f) : 0.f;
        const float flash = !g_armor ? (since < kCrackRun ? 0.55f * since / kCrackRun : since < 24.f ? 1.f - (since - kCrackRun) / 15.f : 0.f) : backAt && g_frame - backAt < 24 ? 0.8f * (1.f - (g_frame - backAt) / 24.f) : hit;
        if (hp) atmos::SetBossGlass(selgame::kBossRec, fx && g_armor ? 1.f : 0.f, 0.f, 0.f, fx ? flash : 0.f, selgame::BossSize(), g_armorRgb);
    }
    if (g_ffa && BossNow() && InMatch()) glassfx::Step();
    else glassfx::Clear();
    if (!g_ffa || !BossNow() || !FightPhase()) {
        if (!InMatch()) { g_armor = true; g_armorLeft = 0; g_armorHit = 0; g_armorTook = 0; for (int i = 0; i < 6; i++) g_hyperAt[i] = 0; }
        return;
    }
    __try {
        const uintptr_t r = Rec(Read<uintptr_t>(game::kStatePtr), selgame::kBossRec);
        const uint8_t s = Read<uint8_t>(r + 5);
        BossGauge();
        static uint8_t act[6] = {};
        for (int i = 0; i < 6; i++) {
            const uint8_t a = Read<uint8_t>(Rec(Read<uintptr_t>(game::kStatePtr), i) + 0x280);
            if (a == 0x1D && act[i] != 0x1D) g_hyperN[i]++;
            act[i] = a;
        }
        if (g_armor) {
            if (s == 2) {
                int by = -1;
                for (int i = 0; i < 6; i++) if (Rec(Read<uintptr_t>(game::kStatePtr), i) == Read<uintptr_t>(r + 0x250)) by = i;
                BreakArmor("grabbed", by);
            }
        } else {
            if (g_armorLeft > 0) g_armorLeft--;
            if (!g_armorLeft && s != 2 && s != 3 && Read<uint8_t>(r + 0x2A9) != 2) { g_armor = true; Log("boss: armor back"); }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
void HitApply(uintptr_t victim, uintptr_t att) {
    if (BossArmorHit(victim, att)) return;
    for (int i = 0; i < 6; i++)
        if (att == reinterpret_cast<uintptr_t>(g_hurtObj[i])) {   // (which way the "attacker" faces = where the hero flies)
            *reinterpret_cast<uint8_t*>(victim + 0x232) = g_hurtDir[i];
            g_hurtNow = true;   // (a stage's hurt box: not the boss's doing)
            reinterpret_cast<void (*)(uintptr_t, uintptr_t)>(kHitApply)(victim, att);
            g_hurtNow = false;
            Log("clash: rec%d hurt: health %d, state %d/%d, speed %.1f, %.1f", i, Read<uint16_t>(victim + game::kCharHealth), Read<uint8_t>(victim + 5), Read<uint8_t>(victim + 0x280), Read<float>(victim + 0x78), Read<float>(victim + 0x7C));
            return;
        }
    PointSwap ps;
    if (g_ffa && g_pointFix) ps.Apply(Read<uintptr_t>(victim + 0x250), victim);
    const uint8_t partner = g_ffa && SnapbackHit(victim, att) ? Read<uint8_t>(att + 0x22F) : 0;
    if (partner) *reinterpret_cast<uint8_t*>(att + 0x22F) = 0;
    reinterpret_cast<void (*)(uintptr_t, uintptr_t)>(kHitApply)(victim, att);
    if (partner) *reinterpret_cast<uint8_t*>(att + 0x22F) = partner;
    ps.Restore();
    if (partner && Read<uint8_t>(victim + 5) == 3 && Read<uint8_t>(victim + 0x2F3) == 2 && !BossNow())   // (not blocked; Boss Clash: a plain knockdown)
        for (int i = 0; i < 6; i++) if (Rec(Read<uintptr_t>(game::kStatePtr), i) == victim) PinStart(i, victim);
}
// Hero Clash: the hero's current target (+0x2C0, another team's hero) is also made its team's point during
// this hero's frame: order +0x569 = 0 and team-table point slot T+0x20+side*0x18 = it, both put back after.
// Grab supers only complete on the other team's point (TheSplitScreenGuy 2026-11-22: Rogue's down-forward + LP+HP grab
// super broke off on anyone but P1 / P2). The point slot of the hero's own team is the hero (it runs as
// the point anyway).
// Heights in move code (TheSplitScreenGuy 2026-12-27: on Splitkeel Yard "the fist comes from the bottom of the screen" in Jin's Blodia
// hyper). Nearly every effect starts from its hero or its hero's floor (+0x574). A few count from the camera instead: S+0x69B0 (the
// ground under the regular camera, 0: Chun-Li, Cammy, Marrow, ...) and Jin's Blodia pieces (object handler 0x1407E0980) from the
// screen's edges, which Hero Clash widens to the whole arena; the sideways fist (0x1407E2A50) never gets a height at all (0). During a hero's own update, and that of each object it owns (+0x28 =
// its record), 69B0 is that hero's floor; Jin's pieces see a regular 640 x 480 screen on his floor, between him and his target.
extern bool g_ffa;
float g_fxFloor[6] = {}, g_fxMid[6] = {};
uint64_t g_fxSeen[6] = {}, g_fxDown[6] = {};
bool g_fxEdge[6] = {};   // Jin's Blodia: down held, so it comes from the screen's edge (TheSplitScreenGuy 2026-12-27)
constexpr uint64_t kFxDownGrace = 12;   // (let go this many frames before it starts still counts)
float FxFloor(uintptr_t rec, int i) {   // its floor; over a hole (kPit, -3000) the last one it had
    const float fl = Read<float>(rec + 0x574);
    if (fl > -2000.f) g_fxFloor[i] = fl;
    return g_fxFloor[i];
}
struct FxView {
    static constexpr int kN = 9;
    static constexpr uint32_t kOff[kN] = {0x69B0, 0x6918, 0x6998, 0x699C, 0x6990, 0x6994, 0x6914, 0x695C, 0x6960};
    uintptr_t st = 0; int n = 0; float old[kN], v0 = 0.f;   // v0: the floor given
    void Set(uintptr_t s, int count, const float* v) {
        st = s; n = count; v0 = v[0];
        for (int k = 0; k < n; k++) { float& f = *reinterpret_cast<float*>(st + kOff[k]); old[k] = f; f = v[k]; }
    }
    void Restore() { for (int k = 0; k < n; k++) *reinterpret_cast<float*>(st + kOff[k]) = old[k]; n = 0; }
};
constexpr uintptr_t kObjRun = 0x14061E520, kBlodia = 0x1407E0980, kBlodiaFist = 0x1407E2A50;   // kObjRun(layer): runs every effect / projectile of a layer
constexpr uint8_t kObjRunPrologue[24] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x1D, 0x33, 0x10, 0x8C, 0x02, 0x0F, 0xB6, 0xC1, 0x48, 0x8B, 0x9C, 0xC3, 0xE8, 0xED, 0x02, 0x00};
// Jin's cockpit pieces (0x1407E11F0 - 0x1407E15C0) sit 320 from the screen's left side, the middle of a 640 screen only.
// The handler picks its function through tables: 0x140AAB810 by +0x34 (the kind), that stub's by +4, the piece's own by +5.
// A kind is a cockpit piece when its first own function is one of those (looked up once).
uintptr_t BlodiaTable(uintptr_t f) {   // the table of "lea r8, table ... jmp [r8 + rax * 8]" near the function's start, 0 = none
    if (f < 0x1407E0000 || f >= 0x1407E4000) return 0;
    const uint8_t* b = reinterpret_cast<const uint8_t*>(f);
    for (int k = 0; k < 0x40; k++) {
        if (b[k] != 0x4C || b[k + 1] != 0x8D || b[k + 2] != 0x05) continue;
        for (int j = k + 7; j < k + 24; j++)
            if (b[j] == 0x49 && b[j + 1] == 0xFF && b[j + 2] == 0x24 && b[j + 3] == 0xC0) return f + k + 7 + *reinterpret_cast<const int32_t*>(b + k + 3);
    }
    return 0;
}
bool BlodiaCockpit(uintptr_t o) {
    static uint32_t kinds = 0; static bool looked = false;
    if (!looked) {
        looked = true;
        for (int kind = 0; kind < 10; kind++) {
            const uintptr_t steps = BlodiaTable(Read<uintptr_t>(0x140AAB810 + kind * 8ull));
            for (int k = 0; steps && k < 2; k++) {
                const uintptr_t own = BlodiaTable(Read<uintptr_t>(steps + k * 8ull)), f = own ? Read<uintptr_t>(own) : 0;
                if (f >= 0x1407E11F0 && f < 0x1407E15C0) kinds |= 1u << kind;
            }
        }
        Log("clash: Blodia cockpit pieces: kinds %03X", kinds);
    }
    const uint8_t kind = Read<uint8_t>(o + 0x34);
    return kind < 10 && (kinds >> kind & 1);
}
// The missiles from the screen's edge: the hits are unseen shells that fly in from the robot's side (init 0x1407E1D70), the
// explosions are drawn apart, anywhere in the 640 beside the left side (init 0x1407E1B70). TheSplitScreenGuy 2026-12-27: they
// have to match, so an explosion goes where a shell stopped (a hero or the floor), else where the lowest one will land.
struct BlodiaShells { float stop[8]; uint64_t at[8]; int n; float flyX, flyH; uint64_t flyAt; float lastX; uint64_t lastAt; } g_fxShell[6] = {};
int BlodiaKind(uintptr_t o) {   // 1 = shell, 2 = explosion, 0 = another piece
    const uint8_t kind = Read<uint8_t>(o + 0x34);
    const uintptr_t steps = kind < 10 ? BlodiaTable(Read<uintptr_t>(0x140AAB810 + kind * 8ull)) : 0, init = steps ? Read<uintptr_t>(steps) : 0;
    return init == 0x1407E1D70 ? 1 : init == 0x1407E1B70 ? 2 : 0;
}
void BlodiaAfter(uintptr_t st, uintptr_t o, int i, int kind, uint8_t step, uint8_t own, float fl) {   // after the piece ran; step / own: its +4 / +5 before
    BlodiaShells& s = g_fxShell[i];
    float* x = reinterpret_cast<float*>(o + 0x50);
    static int logged = 0;
    if (kind == 1 && own == 0) {
        const float h = Read<float>(o + 0x54) - fl, vx = Read<float>(o + 0x78), vy = Read<float>(o + 0x7C);
        if (Read<uint8_t>(o + 5) != 0) {
            s.stop[s.n & 7] = *x; s.at[s.n & 7] = g_frame; s.n++; s.lastX = *x; s.lastAt = g_frame;
            if (logged++ < 400) Log("clash: rec%d Blodia shell stops at x %.0f, %.0f above the floor", i, *x, h);
        } else if (vy < 0.f && (s.flyAt != g_frame || h < s.flyH)) {
            s.flyAt = g_frame; s.flyH = h; s.flyX = *x + vx * (h > 0.f ? h / -vy : 0.f); s.lastX = s.flyX; s.lastAt = g_frame;
        }
    } else if (kind == 2 && step == 0) {
        const float was = *x; const char* how = "as it was";
        int best = -1;
        for (int k = 0; k < 8; k++) if (s.at[k] && g_frame - s.at[k] <= 20 && (best < 0 || s.at[k] > s.at[best])) best = k;
        if (best >= 0) { *x = s.stop[best]; s.at[best] = 0; how = "a shell's stop"; }
        else if (s.flyAt && g_frame - s.flyAt <= 1) { *x = s.flyX + static_cast<float>(Rnd() % 361) - 180.f; how = "a shell's landing"; }
        else if (s.lastAt && g_frame - s.lastAt <= 90) { *x = s.lastX + static_cast<float>(Rnd() % 481) - 240.f; how = "around the last shell"; }   // (a few shells, some 60 explosions a hyper)
        else {   // none about: somewhere the shells reach (~1600 from the robot's side)
            const float l = Read<float>(st + 0x6990), r = Read<float>(st + 0x6994), u = (std::min)(r - l, 1600.f) * static_cast<float>(Rnd() % 1000) / 1000.f;
            *x = Read<uint16_t>(o + 0x174) == 0 ? r - u : l + u; how = "in reach";
        }
        *x = (std::max)(Read<float>(st + 0x6990) + 20.f, (std::min)(Read<float>(st + 0x6994) - 20.f, *x));
        if (logged++ < 400) Log("clash: rec%d Blodia explosion at x %.0f (%s, was %.0f)", i, *x, how, was);
    }
}
// Other hypers' pieces that count from a regular screen's middle (S+0x6914) or sail in from its side: Jill's zombie and dogs, Ruby
// Heart's ship (TheSplitScreenGuy 2026-12-28: "the giant zombie didn't spawn"). In the clash view they start far away and give up before
// they arrive, so they see a regular screen around their hero and his target, like Jin's pieces. Found by which code reads
// those fields; `kinds` = the object's +0x34 values it is for (bit n), 0 = all.
constexpr uintptr_t kJillRocket = 0x14077F950;
constexpr uintptr_t kTronServbot = 0x14065C080;   // the Servbot at Tron's side (her King Servbot hyper is him); its code is apart from the others
struct FxPiece { uint32_t fn, kinds; };
constexpr FxPiece kFxRegular[] = {
    {0x760410, 0}, {0x761EF0, 0}, {0x763090, 1u << 2}, {0x7638B0, 1u << 2}, {0x763A80, 0}, {0x767860, 0}, {0x77D7C0, 0}, {0x77D9C0, 0},
    {0x77F950, 0}, {0x780050, 0}, {0x782290, 0}, {0x792B20, 0}, {0x79C420, 1u}, {0x7A0DD0, 3u << 9}, {0x7ADA80, 0}, {0x7AFAB0, 0},
    {0x7B01D0, 0}, {0x7B4B50, 0}, {0x7B8160, 0}, {0x7BA920, 0},
    {0x7894C0, 0x1Fu << 16},   // Ruby Heart's ship, its cannons and shots (not her ghosts)
};
bool FxRegular(uintptr_t fn, uint8_t kind) {
    for (const FxPiece& p : kFxRegular) if (fn == 0x140000000ull + p.fn) return !p.kinds || (kind < 32 && (p.kinds >> kind & 1));
    return false;
}
void FxTell(uintptr_t fn, uint8_t kind, uint8_t hero) {   // each sort of piece once, for the tests
    static uint64_t seen[256] = {}; static int n = 0;
    const uint64_t key = fn << 8 | kind;
    for (int k = 0; k < n; k++) if (seen[k] == key) return;
    if (n >= 256) return;
    seen[n++] = key;
    Log("clash: piece %llX kind %02X of hero %d%s", static_cast<unsigned long long>(fn), kind, hero, FxRegular(fn, kind) ? ", regular screen" : "");
}
void ObjRun(uint8_t layer) {   // (replaces the game's own 53-byte loop, in every mode)
    const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
    const bool clash = g_ffa && selgame::HeroClash();
    for (int i = 0; clash && st && i < 6; i++) {   // who holds down (players only)
        const int pl = TeamPlayer(i & 1, i >> 1);
        if (Read<uint8_t>(Rec(st, i) + 0x6B1) == 0 && input::Connected(pl) && (input::Word(pl) & game::kDown)) g_fxDown[i] = g_frame;
    }
    for (uintptr_t o = Read<uintptr_t>(st + 0x2EDE8 + layer * 8ull); o; o = Read<uintptr_t>(o + 0x10)) {
        const uintptr_t fn = Read<uintptr_t>(o + 0x18);
        FxView view; int shell = 0, hero = -1; uint8_t step = 0, own5 = 0;
        // A hero's own pieces (code 0x140750000 - 0x140800000) leave when their hero is not the team's point (+0x569 != 0), like
        // after a tag. In a clash every hero is one, also while his pieces run: Jill's kneeling hyper lost its helper as the
        // second / third of a team and she waited for it, kneeling, for the rest of the match (2026-12-27).
        // And their team's point in the team table too, with their target as the other team's (PointSwap, as in the hero's own
        // frame): the helpers of 3P - 6P looked for 1P and 2P there (2026-12-28: Jill's monster only came for 1P).
        uint8_t* ordAt = nullptr; uint8_t ord = 0; PointSwap ps;
        if (clash) {
            const uintptr_t own = Read<uintptr_t>(o + 0x28), first = Rec(st, 0);
            const int i = own >= first && own < first + 6 * game::kSideBlockStride && (own - first) % game::kSideBlockStride == 0 ? int((own - first) / game::kSideBlockStride) : -1;
            if (i >= 0) {
                const bool piece = (fn >= 0x140750000 && fn < 0x140800000) || fn == kTronServbot;
                if (g_pointFix && piece) {
                    const uintptr_t foe = Read<uintptr_t>(own + 0x2C0);
                    if (foe >= first && foe < first + 6 * game::kSideBlockStride && (foe - first) % game::kSideBlockStride == 0) ps.Apply(own, foe);
                }
                if (g_pointFix && !ps.on && piece && (ord = Read<uint8_t>(own + 0x569)) != 0) { ordAt = reinterpret_cast<uint8_t*>(own + 0x569); *ordAt = 0; }
                const float fl = FxFloor(own, i);
                if (fn == kBlodiaFist) *reinterpret_cast<float*>(o + 0x54) = fl;
                const bool regular = fn >= 0x140750000 && fn < 0x140800000 && FxRegular(fn, Read<uint8_t>(o + 0x34));
                if (fn >= 0x140750000 && fn < 0x140800000) FxTell(fn, Read<uint8_t>(o + 0x34), Read<uint8_t>(own + 1));
                if (fn == kBlodia || fn == kBlodiaFist || regular) {
                    if (g_frame - g_fxSeen[i] > 90) {   // a new hyper: where the screen's middle would be (kept until its last piece is gone)
                        const float x = Read<float>(own + 0x50);
                        uintptr_t foe = Read<uintptr_t>(own + 0x2C0);
                        float d = foe >= first && foe < first + 6 * game::kSideBlockStride ? (Read<float>(foe + 0x50) - x) * 0.5f : 0.f;
                        d = d < -200.f ? -200.f : d > 200.f ? 200.f : d;
                        g_fxMid[i] = x + d;
                        g_fxEdge[i] = !regular && g_fxDown[i] && g_frame - g_fxDown[i] <= kFxDownGrace;
                        static int told = 0;
                        if (!regular && told++ < 40) Log("clash: rec%d Blodia comes from %s (down last held %lld frames before)", i, g_fxEdge[i] ? "the screen's edge" : "nearby", g_fxDown[i] ? static_cast<long long>(g_frame - g_fxDown[i]) : -1LL);
                        static int logged = 0;
                        if (logged++ < 20) Log("clash: rec%d %s: a regular screen around x %.0f on floor %.0f (edges were %.0f..%.0f, %.0f..%.0f, ground %.0f)", i, regular ? "hyper pieces" : "Blodia", g_fxMid[i], fl,
                                               Read<float>(st + 0x6990), Read<float>(st + 0x6994), Read<float>(st + 0x699C), Read<float>(st + 0x6998), Read<float>(st + 0x69B0));
                    }
                    g_fxSeen[i] = g_frame;
                    float m = g_fxMid[i];
                    if (fn == kJillRocket && i == g_bigRec) m += (g_bigNow - 1.f) * (Read<uint16_t>(o + 0x174) ? 267.f : -267.f);   // they burst that far past the middle: a big Jill's go farther
                    float v[FxView::kN] = {fl, fl + 95.f, fl + 335.f, fl - 145.f, m - 320.f, m + 320.f, m, m, fl + 95.f};
                    if (g_fxEdge[i]) { v[4] = Read<float>(st + 0x6990); v[5] = Read<float>(st + 0x6994); v[6] = v[7] = (v[4] + v[5]) * 0.5f; if (fn == kBlodia && BlodiaCockpit(o)) v[4] = v[6] - 320.f; else if (fn == kBlodia && (shell = BlodiaKind(o)) != 0) { hero = i; step = Read<uint8_t>(o + 4); own5 = Read<uint8_t>(o + 5); } }   // the real screen's sides and middle (0x6914 is 320 from the left side), his floor's height
                    view.Set(st, FxView::kN, v);
                } else {
                    view.Set(st, 1, &fl);
                }
            }
        }
        const bool rocket = fn == kJillRocket && Read<uint8_t>(o + 4) == 1 && Read<uint8_t>(o + 5) == 0;
        const float mid = rocket ? Read<float>(st + 0x6914) : 0.f;
        reinterpret_cast<void (*)(uintptr_t)>(fn)(o);
        if (rocket && Read<uint8_t>(o + 5) == 1) {
            static int told = 0;
            const uintptr_t v = Read<uintptr_t>(0x142EEEC50);
            if (told++ < 30) Log("clash: Jill's rocket bursts at %.0f %.0f: hit %d, middle %.0f + %.0f / %.0f / %.0f, way %d", Read<float>(o + 0x50), Read<float>(o + 0x54), Read<uint8_t>(o + 0x22A), mid, v ? Read<float>(v + 4) : 0.f, v ? Read<float>(v + 8) : 0.f, v ? Read<float>(v + 16) : 0.f, Read<uint16_t>(o + 0x174));
        }
        ps.Restore();
        if (ordAt && *ordAt == 0) *ordAt = ord;
        if (shell && Read<uintptr_t>(o + 0x18) == fn) BlodiaAfter(st, o, hero, shell, step, own5, view.v0);
        if (view.n && view.v0 > 1.f && Read<uintptr_t>(o + 0x18) == fn && Read<float>(o + 0x54) == 0.f && Read<float>(o + 0x50) != 0.f) {   // a find for tests: other effects left at height 0
            static uintptr_t seen[24] = {}; static int ns = 0; bool had = ns >= 24;
            for (int k = 0; k < ns; k++) had |= seen[k] == fn;
            if (!had) { seen[ns++] = fn; Log("clash: effect %llX (hero %d) stays at height 0, floor %.0f", static_cast<unsigned long long>(fn), Read<uint8_t>(Read<uintptr_t>(o + 0x28) + 1), view.v0); }
        }
        view.Restore();
    }
}
bool InstallObjRun() {
    auto* fn = reinterpret_cast<uint8_t*>(kObjRun);
    if (memcmp(fn, kObjRunPrologue, sizeof(kObjRunPrologue)) != 0) return false;
    uint8_t patch[14] = {0xFF, 0x25, 0, 0, 0, 0};
    const uintptr_t to = reinterpret_cast<uintptr_t>(&ObjRun);
    memcpy(patch + 6, &to, 8);
    DWORD old;
    if (!VirtualProtect(fn, sizeof(patch), PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(fn, patch, sizeof(patch));
    VirtualProtect(fn, sizeof(patch), old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, sizeof(patch));
    return true;
}
// Spider-Man's Maximum Spider (action 0x1D, +0x299 = 4): from the wall he dives at his target, then from each screen edge back at whoever
// he hit, 5 hits in all. A dive gets 30 frames (+0x30, about 1150 units): enough for a regular screen, not for the clash view, so
// it ended after the first hit (TheSplitScreenGuy 2026-12-28). In a clash the first dive goes on until it meets an edge or the floor, and
// after a hit he turns at edges a regular screen apart, around the hero he hit. His data d = record + 0x36C: +0x19 hit, +0x1B edges
// met now (1 right, 2 left, 4 floor, 8 top), +0x1D the ones before, +0x20 the hero he hit. Slots: his steps "dive" and "at the edge".
constexpr uintptr_t kSpiderDive = 0x140699A90, kSpiderEdge = 0x140699C80, kSpiderSlots = 0x140A83A50;
struct SpiderRun { float lo, hi, top; bool set; uint8_t at; int first; } g_spider[6] = {};
void SpiderStep(uintptr_t rec, uintptr_t d, uintptr_t fn) {
    using Fn = void (*)(uintptr_t, uintptr_t);
    const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
    int i = -1;
    for (int k = 0; st && k < 6; k++) if (Rec(st, k) == rec) i = k;
    if (i < 0 || !g_ffa || !g_pointFix || !selgame::HeroClash()) { reinterpret_cast<Fn>(fn)(rec, d); return; }
    SpiderRun& s = g_spider[i];
    auto& lo = *reinterpret_cast<float*>(st + 0x6990); auto& hi = *reinterpret_cast<float*>(st + 0x6994); auto& top = *reinterpret_cast<float*>(st + 0x6998);
    auto& edge = *reinterpret_cast<uint8_t*>(rec + 0x2AD); auto& left = *reinterpret_cast<uint16_t*>(rec + 0x30);
    const float was[3] = {lo, hi, top}, x = Read<float>(rec + 0x50), y = Read<float>(rec + 0x54), vx = Read<float>(rec + 0x78);
    const bool dive = fn == kSpiderDive, hit = Read<uint8_t>(d + 0x19) != 0 || (Read<uint8_t>(rec + 0x22A) != 0);
    if (dive && left == 30 && !Read<uint8_t>(d + 0x19)) { s.first = 0; s.set = false; }
    if (dive && !hit && left <= 2 && s.first++ < 90) left = 2;
    if (dive && hit && (!s.set || left == 30)) {   // a new pair of edges at the first hit and at each dive after it
        uintptr_t v = Read<uint8_t>(d + 0x19) ? Read<uintptr_t>(d + 0x20) : Read<uintptr_t>(rec + 0x240);
        const uintptr_t a = Rec(st, 0);
        if (v < a || v >= a + 6 * game::kSideBlockStride) v = rec;
        const float vx0 = Read<float>(v + 0x50), vy0 = Read<float>(v + 0x54), m = (std::max)(lo + 320.f, (std::min)(hi - 320.f, vx0));
        s.lo = (std::max)(lo, m - 320.f); s.hi = (std::min)(hi, m + 320.f);
        s.top = (std::min)(top, (std::max)(vy0 + 260.f, y + 160.f)); s.at = 0;
        if (!s.set) left = (std::max)(left, static_cast<uint16_t>(24));   // (the rest of the first dive: to the edge)
        s.set = true;
        static int logged = 0;
        if (logged++ < 60) Log("clash: rec%d Maximum Spider turns at %.0f..%.0f, top %.0f (view %.0f..%.0f, he is at %.0f)", i, s.lo, s.hi, s.top, lo, hi, x);
    }
    if (s.set && hit) {
        if (dive) s.at = vx > 0.f && x + vx >= s.hi - 32.f ? 1 : vx < 0.f && x + vx <= s.lo + 32.f ? 2 : 0;
        if (s.at) edge = s.at;
        lo = s.lo + 32.f; hi = s.hi - 32.f; top = s.top;
    }
    reinterpret_cast<Fn>(fn)(rec, d);
    lo = was[0]; hi = was[1]; top = was[2];
}
void SpiderDive(uintptr_t rec, uintptr_t d) { SpiderStep(rec, d, kSpiderDive); }
void SpiderEdge(uintptr_t rec, uintptr_t d) { SpiderStep(rec, d, kSpiderEdge); }
void InstallSpider() {
    auto* slot = reinterpret_cast<uintptr_t*>(kSpiderSlots);
    if (slot[0] != kSpiderDive || slot[1] != kSpiderEdge) { Log("clash: Maximum Spider's steps unexpected, left alone"); return; }
    DWORD old;
    if (!VirtualProtect(slot, 16, PAGE_READWRITE, &old)) return;
    slot[0] = reinterpret_cast<uintptr_t>(&SpiderDive); slot[1] = reinterpret_cast<uintptr_t>(&SpiderEdge);
    VirtualProtect(slot, 16, old, &old);
}
// Gambit's jump to the wall: Cajun Explosion (step 0x140704EB0, frames left in +0x30) and Cajun Escape (0x140705ED0, 0x1407061A0,
// +0x32). He grabs the wall when his frames are up and he is at the edge (+0x2AD: 1 right, 2 left), else he lands and nothing happens.
// A regular screen's edge is always in reach; the clash view's edges are the stage's ends, so the explosion failed (2026-12-28).
// In a clash he flies about a regular screen, over his target if that is on his way, and the wall is there.
constexpr uintptr_t kGambitFly[3] = {0x140704EB0, 0x140705ED0, 0x1407061A0}, kGambitSlot[3] = {0x140A90050, 0x140A8FFD0, 0x140A90020};
constexpr uint32_t kGambitTimer[3] = {0x30, 0x32, 0x32};
struct GambitFly { int last = -1; float to = 0.f; } g_gambit[6];
void GambitStep(uintptr_t rec, uintptr_t d, int w) {
    using Fn = void (*)(uintptr_t, uintptr_t);
    const Fn own = reinterpret_cast<Fn>(kGambitFly[w]);
    const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
    int i = -1;
    for (int k = 0; st && k < 6; k++) if (Rec(st, k) == rec) i = k;
    if (i < 0 || !g_ffa || !g_pointFix || !selgame::HeroClash()) { own(rec, d); return; }
    GambitFly& s = g_gambit[i];
    const int left = Read<int16_t>(rec + kGambitTimer[w]);
    if (left < 0) { s.last = -1; own(rec, d); return; }
    auto& x = *reinterpret_cast<float*>(rec + 0x50); auto& vx = *reinterpret_cast<float*>(rec + 0x78);
    auto& edge = *reinterpret_cast<uint8_t*>(rec + 0x2AD);
    const bool right = Read<uint8_t>(rec + 0x282) != 0;
    if (left > s.last) {   // a new jump
        const uintptr_t t = Read<uintptr_t>(rec + 0x2C0), a = Rec(st, 0);
        const float ahead = t >= a && t < a + 6 * game::kSideBlockStride ? (Read<float>(t + 0x50) - x) * (right ? 1.f : -1.f) : 0.f;
        float reach = ahead > 0.f ? (std::max)(420.f, (std::min)(950.f, ahead + 300.f)) : (std::max)(120.f, 420.f + ahead);
        reach = (std::min)(reach, 30.f * static_cast<float>(left + 1));
        const float lo = Read<float>(st + 0x6990) + 32.f, hi = Read<float>(st + 0x6994) - 32.f;
        s.to = (std::max)(lo, (std::min)(hi, x + (right ? reach : -reach)));
        static int logged = 0;
        if (logged++ < 60) Log("clash: rec%d Gambit's wall at %.0f (he is at %.0f, target %.0f ahead, %d frames)", i, s.to, x, ahead, left);
    }
    s.last = left ? left : -1;
    vx = (s.to - x) / static_cast<float>(left + 1);
    const uint8_t was = edge;
    if (left == 0) edge = right ? 1 : 2;
    own(rec, d);
    if (left == 0) edge = was;
}
void GambitFly0(uintptr_t rec, uintptr_t d) { GambitStep(rec, d, 0); }
void GambitFly1(uintptr_t rec, uintptr_t d) { GambitStep(rec, d, 1); }
void GambitFly2(uintptr_t rec, uintptr_t d) { GambitStep(rec, d, 2); }
void InstallGambit() {
    void (*const to[3])(uintptr_t, uintptr_t) = {&GambitFly0, &GambitFly1, &GambitFly2};
    for (int k = 0; k < 3; k++) if (*reinterpret_cast<uintptr_t*>(kGambitSlot[k]) != kGambitFly[k]) { Log("clash: Gambit's wall steps unexpected, left alone"); return; }
    for (int k = 0; k < 3; k++) {
        auto* slot = reinterpret_cast<uintptr_t*>(kGambitSlot[k]);
        DWORD old;
        if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return;
        *slot = reinterpret_cast<uintptr_t>(to[k]);
        VirtualProtect(slot, 8, old, &old);
    }
}
// Zangief's Ultra Final Atomic Buster (hyper number 17): two leaps with the one he holds (+0x06 = 3, +0x07 = 2 / 3 forward, 7 / 8 back),
// so fast that only the screen's edge stops them: 270 and 470 units in a normal match, the whole stage in the clash view
// (TheSplitScreenGuy 2026-12-28: "flying to the right edge and then the left edge"). In a clash they end where a regular screen would.
struct GiefLeap { int step = 0; float from = 0.f; } g_gief[6];
float GiefSpeed(uintptr_t rec, int i) {   // before his frame: the speed he had if it was cut for this frame, else NaN
    const uint8_t* b = reinterpret_cast<const uint8_t*>(rec);
    GiefLeap& s = g_gief[i];
    const int step = b[1] == 1 && b[5] == 0 && b[6] == 3 && b[0x280] == 0x1D && b[0x299] == 17 ? (b[7] == 2 || b[7] == 3 ? 1 : b[7] == 7 || b[7] == 8 ? 2 : 0) : 0;
    const float x = Read<float>(rec + 0x50);
    if (step != s.step) { s.step = step; s.from = x; }
    if (!step) return NAN;
    auto& vx = *reinterpret_cast<float*>(rec + 0x78);
    const float was = vx, reach = step == 1 ? 270.f : 470.f, left = (std::max)(0.f, reach - std::fabs(x - s.from));
    if (std::fabs(was) <= left) return NAN;
    vx = was < 0.f ? -left : left;
    return was;
}
void FighterFrameInner(uintptr_t rec) {
    using Fn = void (*)(uintptr_t);
    float giefWas = NAN;
    FxView view;
    if (g_ffa && selgame::HeroClash()) {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        for (int i = 0; st && i < 6; i++) if (Rec(st, i) == rec) { const float fl = FxFloor(rec, i); view.Set(st, 1, &fl); if (g_pointFix) giefWas = GiefSpeed(rec, i); }
    }
    uint8_t* b = reinterpret_cast<uint8_t*>(rec);
    PointSwap ps;
    if (g_pointFix && g_ffa) ps.Apply(rec, Read<uintptr_t>(rec + 0x2C0));
    if (!g_pointFix || b[0x569] == 0) {
        reinterpret_cast<Fn>(kFighterFrame)(rec);
    } else {
        uint8_t ord = b[0x569];
        b[0x569] = 0;
        reinterpret_cast<Fn>(kFighterFrame)(rec);
        if (b[0x569] == 0) b[0x569] = ord;
    }
    if (giefWas == giefWas && b[6] == 3 && (b[7] == 2 || b[7] == 3 || b[7] == 7 || b[7] == 8)) *reinterpret_cast<float*>(rec + 0x78) = giefWas + Read<float>(rec + 0x84);   // (still flying: the game's own speed goes on)
    view.Restore();
    ps.Restore();
}
extern bool g_ffa;
// Hero Clash: no tag hand-overs. A point's +0x364 (set by tag combos, partner-bringing supers, a KO'd
// point asking for the next one) makes FUN_14061F030, after the fighter frames, bring the partner of
// +0x31F in: +0x00 = 1, +0x170 = 0 (hidden), +0x04 = 1, action 0x1C (jump in), +0x31D = 0x708. In Hero
// Clash that partner is already fighting, so it went invisible / hung in the air (TheSplitScreenGuy 2026-11-22: Gambit
// invisible after his super, frozen in a hit pose at his KO). The request is cleared right after the frame
// that set it.
// Super-freeze release for every hero (TheSplitScreenGuy 2026-11-24: heroes froze when another hero started a hyper; the
// hero KO'd by a round-ending hyper stayed in its hit pose). A hyper's start (FUN_140622190 / 622370 /
// 622530 / 625680) sets the attacker's +0x310 |= its side bit; a hero whose target (+0x2C0) has +0x310 set
// skips its whole update (FUN_14063E4A0's first check). The game's release - FUN_140625570(rec): +0x311
// counts down, and when it runs out or the hero leaves its super-start (+0x05 != 0, action not 0x1C / 0x1D)
// +0x310 = 0 and all palettes reload; then FUN_1406255F0 lifts the other side's darkening - runs in
// FUN_1406283A0 once per fight tick, but only for the two team points ([S+0x32500] / [S+0x32518]). In Hero
// Clash any hero can super, so the same release runs here, once per tick right before the hero's own
// frame, for heroes that aren't a point at that moment. (Retarget's 2-s clear only ran while the round was
// fought, not after the last KO.)
// The freeze mask S+0x324E6 is rebuilt by FUN_1406283A0 from the two points' +0x310 only, and the hyper's
// flash step (anim 0x1600, ~44 ticks) waits on its side's bit there: a non-point hero skipped its flash
// (1600 -> 1602 in one tick, trace 2026-11-24) and its +0x310 then stayed set (nothing ended the flash), so
// everyone targeting it stood frozen until the 2-s clear (seen: the hero KO'd by it held in its hit pose,
// another hero frozen mid-move). So once per fight tick, before the first hero's frame (= right after
// FUN_1406283A0), every non-point hero with +0x310 gets the game's release step and its remaining bits go
// into the mask - exactly what the game does for the points.
constexpr uintptr_t kFreezeTick = 0x140625570, kFreezeEnd = 0x1406255F0;
constexpr uintptr_t kPalMode = 0x1406146D0;   // FUN_1406146D0(rec, mode): 2 = hyper darkening on, 10 = off
void FreezeAll(uintptr_t st) {
    uintptr_t p0 = Read<uintptr_t>(st + 0x32500), p1 = Read<uintptr_t>(st + 0x32518);
    uint8_t extra = 0;
    for (int j = 0; j < 6; j++) {
        uintptr_t r = Rec(st, j);
        auto* b = reinterpret_cast<uint8_t*>(r);
        if (!b[0] || !b[0x310] || r == p0 || r == p1) continue;   // the game handles its points
        reinterpret_cast<void (*)(uintptr_t)>(kFreezeTick)(r);
        if (!b[0x310]) {
            reinterpret_cast<void (*)(uintptr_t)>(kFreezeEnd)(r);
            static int logged = 0;
            if (logged++ < 20) Log("clash: super freeze of ch %02X released (not a point)", b[1]);
        }
        extra |= b[0x310];
    }
    if (extra) *reinterpret_cast<uint8_t*>(st + 0x324E6) |= extra;
    // Hyper darkening left behind (TheSplitScreenGuy 2026-12-10: a hero stayed dark after a hyper until it was hit or did its own
    // hyper). A hyper's start darkens the other side through its three team slots ([S+0x32500 / 0x32508 / 0x32510
    // + side * 0x18], FUN_1406146D0 mode 2: the 8 palette entries of the hero's bank, S+0x1040 + rec+0x172 * 0x38,
    // state +8 = 2) and the release lifts the same slots (mode 10, state 1) - but Hero Clash retargets those slots
    // between the two, so the hero darkened isn't always the one lifted. Once no hyper freezes the fight any more
    // (no hero's +0x310, freeze mask 0) every hero still dark is lifted the game's way.
    bool frozen = *reinterpret_cast<uint8_t*>(st + 0x324E6) != 0;
    for (int j = 0; j < 6 && !frozen; j++) {
        auto* b = reinterpret_cast<uint8_t*>(Rec(st, j));
        if (b[0] && b[0x310]) frozen = true;
    }
    if (!frozen) {
        for (int j = 0; j < 6; j++) {
            uintptr_t r = Rec(st, j);
            auto* b = reinterpret_cast<uint8_t*>(r);
            if (!b[0]) continue;
            uintptr_t bank = st + 0x1040 + uintptr_t(intptr_t(*reinterpret_cast<int16_t*>(r + 0x172))) * 0x38;
            // e154: state 2 lasts one frame (FUN_140613390 copies the halved colours to the working palette, S+0x2C40 + slot
            // * 0x20, and clears the state), so what is on screen counts: a working entry that is exactly the darkened source.
            const int slot = *reinterpret_cast<int16_t*>(r + 0x172);
            if (slot < 0 || slot > 0x78) continue;
            bool dark = false;
            for (int k = 0; k < 8 && !dark; k++) {
                const uint32_t state = Read<uint32_t>(bank + 8 + k * 0x38);
                if (state) { dark = state == 2; continue; }
                const auto* src = reinterpret_cast<const uint16_t*>(bank + 0x18 + k * 0x38);
                const auto* on = reinterpret_cast<const uint16_t*>(st + 0x2C40 + uintptr_t(slot + k) * 0x20);
                bool same = true, differs = false;
                for (int c = 0; c < 16 && same; c++) {
                    same = on[c] == uint16_t((src[c] >> 1 & 0x777) | (src[c] & 0xF000));
                    differs |= on[c] != src[c];
                }
                dark = same && differs;
            }
            if (!dark) continue;
            reinterpret_cast<void (*)(uintptr_t, int)>(kPalMode)(r, 10);
            static int logged = 0;
            if (logged++ < 20) Log("clash: hyper darkening on ch %02X lifted (left behind)", b[1]);
        }
    }
}
void FreezeRelease(uintptr_t rec) {
    if (!g_ffa) return;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        int i = static_cast<int>((rec - (st + game::kCharRecBase)) / game::kSideBlockStride);
        if (i < 0 || i > 5 || rec != Rec(st, i)) return;
        // New fight tick = the first hero frame, or a hero that already ran since the last pass.
        static unsigned done = 0;
        if (!done || (done & (1u << i))) { done = 0; FreezeAll(st); }
        done |= 1u << i;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Platforms (custom stage "platform" layers, 2026-12-13). MvC2 keeps each fighter's own floor height at +0x574 (set at
// the match start, 0) and stands, walks, crouches, jumps and lands on it (plattest.ps1: raised to 250, the fighters
// stood and fought up there; shadows follow it too). So before each fighter's update its floor is set to the highest
// platform under it - one it is over (x in the span) and not below (y >= surface): a jump from under passes up through
// and lands on the way down. Walking off the end puts the floor back and the game makes it fall; a player's double tap
// down (a CPU fighter's crouch, anim group 3 at +0x1A1) on a platform drops through it (that platform is skipped until
// the fighter is below it or off its span).
constexpr float kStep = 24.f;            // solid boxes: a step this low is walked up and down
float g_plat[3 * 81]; int g_platN = 0;   // (x0, x1, surface y); customstage RunTriggers (game thread)
uint8_t g_platSticky[81] = {}, g_killSticky[64] = {};   // bit 0 "stickyEdges", bit 1 (platforms) "noDrop"
bool g_sticky = false;
float g_platD[2 * 81] = {};              // "boxesMove": how far each went since the last frame (dx, dy), in g_plat's order
float g_carry[2 * 6] = {};               // ... and took each hero along
float g_platSl[81] = {};                 // a ramp's slope (a tilted solid box); the surface y is the one at its middle
float PlatY(int p, float x) {
    const float* q = g_plat + 3 * p;
    return q[2] + g_platSl[p] * ((x < q[0] ? q[0] : x > q[1] ? q[1] : x) - (q[0] + q[1]) * 0.5f);
}
// Kill boxes and "no floor" (TheSplitScreenGuy 2026-12-26: "a kill box, like a void"), Hero Clash only: x0, x1, bottom, top, slope as
// g_box. One that reaches under the floor is also a hole in it: the hero's floor there is kPit.
constexpr float kPit = -3000.f, kVoidY = -200.f;   // (kVoidY: without a floor, K.O. this far under floor level - out of sight behind the panel)
float g_kill[5 * 64]; int g_killN = 0; bool g_noFloor = false;
// The Danger Room's hologram floor (TheSplitScreenGuy 2026-12-27: "I like the idea for the flickering hologram floor"): when the
// room switches to a stage with gaps, a floor of light lies over them for a few seconds and nothing kills or hurts. On a
// floating stage it comes up from under the heroes and lifts them to the deck. It is the last platform of g_plat (g_holoP),
// put there every frame by PartyHoloApply. Its clock stands still in pauses and hyper freezes (not on the way up).
constexpr double kHoloRise = 450.0, kHoloAll = 4000.0;   // ms: the way up; until it is gone (the switch's own veil covers the first second)
double g_holoT = -1.0, g_holoLast = 0.0;                 // ms since the switch, -1 = none
float g_holoFrom = 0.f, g_holoTo = 0.f, g_holoY = 0.f;
int g_holoP = -1; bool g_holoReal = false, g_holoSettle = false;
float g_holoSpan[2 * 32]; int g_holoSpans = 0;           // where it is needed (x0, x1)
uint8_t g_platGo[81] = {}; bool g_anyGo = false;   // floors that switch off within the next seconds (PartySetLeaving, e172), in g_plat's order: no ground to stay on either
struct RealGround { bool was = g_holoReal; RealGround() { g_holoReal = true; } ~RealGround() { g_holoReal = was; } };   // Support / KillAt as if it were gone already
bool HoleAt(float x) {
    if (g_noFloor) return true;
    for (int k = 0; k < g_killN; k++) { const float* q = g_kill + 5 * k; if (q[2] < -1.f && x >= q[0] && x <= q[1]) return true; }
    return false;
}
bool KillAt(float x, float y) {   // a hero standing at x, y touches one
    if (g_holoT >= 0.0 && !g_holoReal) return false;
    if (g_noFloor && y < kVoidY) return true;
    for (int k = 0; k < g_killN; k++) {
        const float* q = g_kill + 5 * k;
        if (x < q[0] || x > q[1]) continue;
        const float up = q[4] * (x - (q[0] + q[1]) * 0.5f);
        if (y < q[3] + up && y + 90.f > q[2] + up) return true;
    }
    return false;
}
bool g_platOwn[6] = {};                  // its floor is ours (put back to g_platBase when no platform holds it)
float g_platBase[6] = {};
int g_platDrop[6] = {-1, -1, -1, -1, -1, -1};
bool g_platLand[6] = {}; float g_platLandY[6] = {};   // came down through its floor in the last step: lands in this one (FighterFrame)
constexpr float kLandSink = 0.5f;
// An air punch / kick that hasn't hit yet (action 0x14, +0x22A = 0) goes on until 42.86 under the floor before it lands
// (FUN_140636F70, DAT_14097EE60). On a platform the hero was put back on top each frame instead and shook there until the
// attack was over (TheSplitScreenGuy 2026-12-26). While g_airSink is set it may be that far under its platform.
constexpr float kAirSink = 43.5f;
bool g_airSink[6] = {};
int g_platDropN = 0;                      // the first this many can be dropped through; the rest are solid boxes' tops
void PlatformFloor(uintptr_t rec) {
    if (!g_platN && !g_killN && !g_noFloor && !(g_platOwn[0] | g_platOwn[1] | g_platOwn[2] | g_platOwn[3] | g_platOwn[4] | g_platOwn[5])) return;
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        const int i = static_cast<int>((rec - (st + game::kCharRecBase)) / game::kSideBlockStride);
        if (i < 0 || i > 5 || rec != Rec(st, i)) return;
        float& fl = *reinterpret_cast<float*>(rec + 0x574);
        // Hero Clash only (TheSplitScreenGuy 2026-12-13): elsewhere a platform layer is only a picture. (The hook stays installed
        // after a Hero Clash match, so a later 1 vs 1 comes through here too.) Off screen: a partner waiting.
        if (!*reinterpret_cast<uint8_t*>(rec) || !g_ffa || !selgame::HeroClash()) {
            if (g_platOwn[i]) { fl = g_platBase[i]; g_platOwn[i] = false; }
            return;
        }
        if (!g_platOwn[i]) g_platBase[i] = fl;
        const float x = Read<float>(rec + 0x50), y = Read<float>(rec + 0x54);
        const bool hole = (g_killN || g_noFloor) && HoleAt(x);
        const float base = hole ? kPit : g_platBase[i];
        int& drop = g_platDrop[i];
        if (drop >= g_platN || (drop >= 0 && (y < g_plat[3 * drop + 2] - 2.f - (std::max)(0.f, g_platD[2 * drop + 1]) || x < g_plat[3 * drop] || x > g_plat[3 * drop + 1]))) drop = -1;
        int best = -1;
        if (Read<uint8_t>(st + 0x324E0) >= 4) g_introY[i] = kPit;
        const float intro = g_introY[i], from = (std::max)(y, intro);   // (intro: held up to where the hero started)
        if (!g_platOwn[i]) g_airSink[i] = false;
        for (int p = 0; p < g_platN; p++) {
            const float* q = g_plat + 3 * p;
            const float under = p == g_holoP ? 900.f : g_airSink[i] && std::fabs(PlatY(p, x) - fl) < kStep ? kAirSink : 1.f + (Read<float>(rec + 0x7C) <= 0.f ? (std::max)(0.f, g_platD[2 * p + 1]) : 0.f);   // (a rising platform meets a falling hero)
            if (p == drop || x < q[0] || x > q[1] || from < PlatY(p, x) - under || PlatY(p, x) <= base) continue;
            if (best < 0 || PlatY(p, x) > PlatY(best, x)) best = p;
        }
        // Dropping through (TheSplitScreenGuy 2026-12-18: a crouch dropped players off, so down-then-up super jumps were impossible
        // from a platform): players double tap down - a second down press within kPlatTapFrames of the first (the pad
        // word as the collection gives it, the same for every pad type; down-forward / down-back count as down).
        // CPU fighters (+0x6B1 = 1, no pad) keep the crouch rule (crouching, anim group 3 at +0x1A1, drops through).
        constexpr uint32_t kPlatTapFrames = 16;   // ~0.27 s at 60 fps, between the two presses' starts
        static uint32_t tick[6] = {}, firstTap[6] = {}, tapAt[6] = {};
        static bool wasDown[6] = {};
        const int pl = TeamPlayer(i & 1, i >> 1);
        const bool human = Read<uint8_t>(rec + 0x6B1) == 0 && input::Connected(pl);
        bool doubleTap = false;
        tick[i]++;
        if (human) {
            const bool down = (input::Word(pl) & game::kDown) != 0;
            if (down && !wasDown[i]) {   // a new press
                if (firstTap[i] && tick[i] - firstTap[i] <= kPlatTapFrames) { tapAt[i] = tick[i]; firstTap[i] = 0; }
                else firstTap[i] = tick[i];
            }
            wasDown[i] = down;
            doubleTap = tapAt[i] && tick[i] - tapAt[i] <= 6 && down;   // (a few frames to land on it, still held)
        } else {
            wasDown[i] = false; firstTap[i] = tapAt[i] = 0;
        }
        const bool onIt = best >= 0 && y < g_plat[3 * best + 2] + 1.f && Read<uint8_t>(rec + 6) == 0;
        if (onIt && best < g_platDropN && !(g_platSticky[best] & 2) && (human ? doubleTap : Read<uint8_t>(rec + 0x1A1) == 3)) {
            drop = best;
            tapAt[i] = 0;
            static int logged = 0;
            if (logged++ < 20) Log("clash: rec%d (%s) on platform %d: drops through (%s)", i, human ? "player" : "CPU", best + 1, human ? "double tap down" : "crouch");
            best = -1;
        }
        // Down a low step of a solid box while standing / walking: straight onto the next one, no little fall (2026-12-26, stairs)
        if (g_platN > g_platDropN && g_platOwn[i] && Read<float>(rec + 0x7C) <= 0.f && Read<uint8_t>(rec + 5) != 3 && std::fabs(y - fl) < 1.f) {
            const float to = best >= 0 ? PlatY(best, x) : base;
            if (y - to > 1.f && y - to <= kStep + 0.5f) *reinterpret_cast<float*>(rec + 0x54) = to;
        }
        if (g_platLand[i]) {
            g_platLand[i] = false;
            if (best >= 0 && std::fabs(PlatY(best, x) - g_platLandY[i]) < kStep) *reinterpret_cast<float*>(rec + 0x54) = PlatY(best, x) - kLandSink;
        }
        if (best >= 0) { fl = PlatY(best, x); g_platOwn[i] = true; }
        else if (hole) { fl = intro; g_platOwn[i] = true; }   // (intro = kPit once the fight is on)
        else if (g_platOwn[i]) { fl = g_platBase[i]; g_platOwn[i] = false; }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
void FighterFrame(uintptr_t rec) {
    FreezeRelease(rec);
    PlatformFloor(rec);
    // Per-hero meters: code that reads the team slot directly (CPU super decisions, TheSplitScreenGuy 2026-11-22: a CPU
    // Gambit kept starting his super; the HUD meter FUN_140651a80) sees this hero's own meter during its
    // update - mirror it into the team slot first (changes still go through +0x558 / +0x560 to g_meter).
    if (g_meterOn) {
        __try {
            uintptr_t st = Read<uintptr_t>(game::kStatePtr);
            int i = st ? static_cast<int>((rec - (st + game::kCharRecBase)) / game::kSideBlockStride) : -1;
            if (i >= 0 && i < 6 && rec == st + game::kCharRecBase + i * game::kSideBlockStride) {
                int side = Read<uint8_t>(rec + 2) & 1;
                *reinterpret_cast<uint8_t*>(st + 0x3255A + side) = g_meter[i].lv;
                *reinterpret_cast<uint16_t*>(st + 0x32556 + side * 2) = g_meter[i].gauge;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    const uintptr_t lst = Read<uintptr_t>(game::kStatePtr);
    const int li = lst ? static_cast<int>((rec - (lst + game::kCharRecBase)) / game::kSideBlockStride) : -1;
    const bool lOwn = li >= 0 && li < 6 && rec == Rec(lst, li) && g_platOwn[li];
    const float lFl = lOwn ? Read<float>(rec + 0x574) : kPit, lY = Read<float>(rec + 0x54);
    // +0x31D = how the hero got into its hyper. 3, 5, 7 and 8 = brought in by a partner: FUN_140625110 (hyper start) then takes no
    // meter and shows no flash, and 8 even outlasts the hyper. Nobody is brought in in Hero Clash, so a hero left with one
    // had free hypers for as long as it lasted (2026-12-26): back to 0, the hero's own hyper.
    if (g_ffa && li >= 0 && li < 6) {
        uint8_t& kind = *reinterpret_cast<uint8_t*>(rec + 0x31D);
        if (kind == 3 || kind == 5 || kind == 7 || kind == 8) {
            static int logged = 0;
            if (logged++ < 20) Log("clash: rec%d (ch %02X) had hyper kind %d (free hypers) -> 0 (state %d, action %02X)", li, Read<uint8_t>(rec + 1), kind, Read<uint8_t>(rec + 5), Read<uint8_t>(rec + 0x280));
            kind = 0;
        }
    }
    const bool watch = g_ffa && g_meterOn && li >= 0 && li < 6;
    const uint8_t frozeWas = watch ? Read<uint8_t>(rec + 0x310) : 0, lvWas = watch ? g_meter[li].lv : 0;
    FighterFrameInner(rec);
    // A hyper that took no meter is logged with what the game knew about it (the team hyper pays a moment after its start).
    if (watch) {
        static int since[6] = {}, logged = 0;
        static uint8_t from[6] = {};
        if (!frozeWas && Read<uint8_t>(rec + 0x310)) { since[li] = 1; from[li] = lvWas; }
        else if (since[li] && ++since[li] > 10) {
            since[li] = 0;
            if (g_meter[li].lv >= from[li] && logged++ < 40)
                Log("clash: FREE HYPER by rec%d (ch %02X): level %d -> %d, kind %d, pending %d, partners %d, action %02X move %02X, cpu %d", li, Read<uint8_t>(rec + 1), from[li], g_meter[li].lv,
                    Read<uint8_t>(rec + 0x31D), Read<uint8_t>(rec + 0x31C), Read<uint8_t>(rec + 0x321), Read<uint8_t>(rec + 0x280), Read<uint8_t>(rec + 0x299), Read<uint8_t>(rec + 0x6B1));
        }
    }
    // Some moves (Guile's flying hypers, actions 15 and 1D) only land when a step STARTS under the floor: this step ends under
    // it, the next one lands. Put back on top in between (HoldSolids), they never landed: 43 s in one move, drawn sliding along
    // under the island (2026-12-26). So the floor stays, and PlatformFloor starts the next step a little under it.
    if (li >= 0 && li < 6) {
        float& y = *reinterpret_cast<float*>(rec + 0x54);
        const auto* lb = reinterpret_cast<const uint8_t*>(rec);
        const bool wasSink = g_airSink[li];
        g_airSink[li] = lOwn && lFl > kPit && (lY >= lFl - 0.01f || wasSink) && y < lFl - 0.01f && y > lFl - kAirSink && lb[0x280] == 0x14 && lb[0x22A] == 0 && lb[5] == 0 &&
                        Read<float>(rec + 0x574) == lFl;
        const bool sunk = !g_airSink[li] && lOwn && lFl > kPit && (lY >= lFl - 0.01f || wasSink) && y < lFl - 0.01f && Read<float>(rec + 0x574) == lFl && Read<uint8_t>(rec + 5) != 2;
        g_platLand[li] = sunk;
        if (sunk) { g_platLandY[li] = lFl; y = lFl - kLandSink; }
        else if (lOwn && g_introY[li] > kPit && lFl > kPit && y < lFl - kLandSink) {
            static int logged = 0;
            if (logged++ < 30) Log("clash: rec%d (ch %02X) under its ground in its intro: %.0f -> %.0f", li, Read<uint8_t>(rec + 1), y, lFl);
            y = lFl - kLandSink;
        }
    }
    if (g_ffa && *reinterpret_cast<uint8_t*>(rec + 0x364)) {
        static int logged = 0;
        if (logged++ < 10) Log("clash: tag hand-over request from ch %02X dropped", Read<uint8_t>(rec + 1));
        *reinterpret_cast<uint8_t*>(rec + 0x364) = 0;
    }
}
// - HeroInput (Hero Clash only, TheSplitScreenGuy 2026-11-22: with one pad P3 / P5 moved with P1): the game copies each
//   side's input struct (S+0x3C66 / 0x3C7A: cur, prev, press, release, ...) to all three of that side's
//   records (+0x668 cur / +0x66A prev / +0x66C press / +0x66E release) and sets their CPU flag +0x6B1 per
//   side, in FUN_140634920 (tail JMP at 0x140619906 in FUN_140619840, which also copies the side struct to
//   +0x67C). After it, every hero gets its own player's pad word instead (players = records: P1 = rec 0 ...
//   P6 = rec 5) with +0x6B1 = 0, or +0x6B1 = 1 (the game's CPU drives it) when that player has no pad.
// - CpuTag (Hero Clash only): FUN_14074C370(rec) = a CPU hero's "tag out / call a partner" decision (called
//   from ~60 move scripts); it indexes the team table with a partner number and sends the hero out (action
//   0x1C). With CPU heroes on both teams in a free-for-all it read a bad pointer and crashed (0x14074C465,
//   2026-11-22). Its entry is detoured: returns 0 (no tag) while g_ffa, else runs the original.
constexpr uintptr_t kCpuTag = 0x14074C370;
constexpr uint8_t kCpuTagPrologue[15] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20};
extern bool g_ffa;
using CpuTagFn = uint64_t (*)(uintptr_t);
CpuTagFn g_cpuTagOrig = nullptr;
uint64_t CpuTag(uintptr_t rec) { return g_ffa ? 0 : g_cpuTagOrig(rec); }
// jmp [rip] entry detour over `len` (>= 14) prologue bytes without RIP-relative code; the trampoline runs
// them and jumps back. nullptr if the bytes differ.
void* EntryDetour(uintptr_t at, const uint8_t* prologue, size_t len, void* to) {
    auto* fn = reinterpret_cast<uint8_t*>(at);
    if (len < 14 || len > 24 || memcmp(fn, prologue, len) != 0) return nullptr;
    auto* tr = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tr) return nullptr;
    memcpy(tr, prologue, len);
    tr[len] = 0xFF; tr[len + 1] = 0x25; memset(tr + len + 2, 0, 4);
    uintptr_t back = at + len;
    memcpy(tr + len + 6, &back, 8);
    uint8_t patch[24] = {0xFF, 0x25, 0, 0, 0, 0};
    uintptr_t dst = reinterpret_cast<uintptr_t>(to);
    memcpy(patch + 6, &dst, 8);
    for (size_t i = 14; i < len; i++) patch[i] = 0x90;
    DWORD old;
    if (!VirtualProtect(fn, len, PAGE_EXECUTE_READWRITE, &old)) return nullptr;
    memcpy(fn, patch, len);
    VirtualProtect(fn, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, len);
    return tr;
}
// - TagRequest (Hero Clash only): FUN_14074C4C0(rec, kind 1..4) = the tag / delayed-hyper-combo request
//   check (partner buttons, CPU decisions); it sets the requester's +0x364 = 0xFF, which makes FUN_14061F030
//   hand over to a partner. Action 0x1D is the normal hyper combo start (FUN_1406C69D0: command + 1 level),
//   but a DHC during it waits for the partner: a CPU Gambit hung mid-super, re-requesting every 0.4 s,
//   and the round couldn't end (TheSplitScreenGuy 2026-11-22). Detoured: returns 0 (no request) while g_ffa.
constexpr uintptr_t kTagRequest = 0x14074C4C0;
constexpr uint8_t kTagRequestPrologue[16] = {0x48, 0x89, 0x5C, 0x24, 0x20, 0x56, 0x57, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x20, 0x0F, 0xB6, 0xFA};
using TagRequestFn = uint64_t (*)(uintptr_t, uint8_t);
TagRequestFn g_tagRequestOrig = nullptr;
uint64_t TagRequest(uintptr_t rec, uint8_t kind) { return g_ffa ? 0 : g_tagRequestOrig(rec, kind); }
// - OnScreen (Hero Clash): the generic "object still on screen?" checks FUN_14060FE40(obj) (x) and
//   FUN_14060FD30(obj) (x and y), ~180 callers (projectiles, beam pieces, summons, effects): FUN_14060FB90
//   projects obj+0x50 through the game's (unzoomed) camera into a 640 x 480 screen and the object counts as
//   on screen within it plus its size margins. The zoom is draw-only, so in Hero Clash anything past the
//   middle third of the view was removed (TheSplitScreenGuy 2026-11-22: Iron Man's Unibeam fired from a corner toward the
//   centre vanished at once - trace: every piece, handler 0x1407D15F0, went to state 3 on its first frame;
//   Jill's zombies / dogs vanished a few steps after appearing at the view edge). When the original says
//   "off screen", the check is redone with the position mapped into the zoomed view ((s - centre) / zoom
//   + centre) and the game's own margins (DAT_14097D630.. / 640 / 480).
// - PartnersJoin (Hero Clash): per-hero action table 0x140A6E800 (run by FUN_14061F030 from rec +0x31C after
//   the fighter frames), entry 5 = FUN_14061FD20(rec): brings the hero's partners (count +0x321, team slots)
//   in for a team hyper - each partner: +0x00 = 1, +0x170 = 0, +0x04 = 1, action 0x1C, +0x31D = 0x305,
//   +0x538 = 0x10FF, moved onto the caller. In Hero Clash nobody joins anyone; with the caller's teammates
//   KO'd the slots pointed back at the caller itself, which then hung in its hyper (TheSplitScreenGuy 2026-11-23: Captain
//   Commando stuck in a hyper, the game re-asking every 8 frames; earlier the same with Gambit). The slot is
//   replaced: skipped while g_ffa. FUN_14061FD20 is also the only place that charges a team hyper (both assist buttons):
//   1 level for the caller + 1 for each partner. Skipping it made the team hyper free (TheSplitScreenGuy 2026-12-26: a player
//   spamming B.B. Hood's hypers without using meter), so the caller pays its own level here, as with no partner left.
constexpr uintptr_t kPartnersJoinSlot = 0x140A6E828, kPartnersJoin = 0x14061FD20, kSpendMeter = 0x14063C030;
void PartnersJoin(uintptr_t rec) {
    if (g_ffa) {
        static int logged = 0;
        *reinterpret_cast<uint8_t*>(rec + 0x321) = 1;   // heroes in the team hyper: this one
        reinterpret_cast<void (*)(uintptr_t, char)>(kSpendMeter)(rec, 1);
        if (logged++ < 10) Log("clash: partner join-in (team hyper) from ch %02X skipped, 1 level paid", Read<uint8_t>(rec + 1));
        return;
    }
    reinterpret_cast<void (*)(uintptr_t)>(kPartnersJoin)(rec);
}
constexpr uintptr_t kOnScreenX = 0x14060FE40, kOnScreenXY = 0x14060FD30, kWorldToScreen = 0x14060FB90;
constexpr uint8_t kOnScreenPrologue[18] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9,
                                           0x48, 0x8D, 0x54, 0x24, 0x30, 0x48, 0x83, 0xC1, 0x50};
using OnScreenFn = uint64_t (*)(uintptr_t);
OnScreenFn g_onScreenXOrig = nullptr, g_onScreenXYOrig = nullptr;
extern float g_zoom;
extern bool g_dynCam;
// 1 = on screen in the zoomed view, 0 = off, -1 = not Hero Clash (use the game's answer).
int ZoomedOnScreen(uintptr_t obj, bool checkY) {
    if (!g_ffa || !g_dynCam || g_zoom <= 1.001f) return -1;
    float s[8] = {};
    reinterpret_cast<void (*)(uintptr_t, float*)>(kWorldToScreen)(obj + 0x50, s);
    const float sw = Read<float>(0x14097D5E8), sh = Read<float>(0x14097D5E4);
    float sx = (s[0] - sw * 0.5f) / g_zoom + sw * 0.5f, sy = (s[1] - sh * 0.5f) / g_zoom + sh * 0.5f;
    const float k630 = Read<float>(0x14097D630), k634 = Read<float>(0x14097D634);
    float w3 = Read<uint8_t>(obj + 0x182) * k630 * Read<float>(obj + 0x6C);
    float w2 = Read<uint8_t>(obj + 0x183) * k630 * Read<float>(obj + 0x6C);
    float w1 = Read<uint16_t>(obj + 0x174) == 0 ? w2 : w3;
    if (static_cast<uint16_t>(static_cast<int>(w2 + w3 + Read<float>(0x14097D644) + sw)) <
        static_cast<uint16_t>(static_cast<int>(sx + Read<float>(0x14097D640) + w1)))
        return 0;
    if (checkY) {
        float h2 = Read<uint8_t>(obj + 0x181) * k634 * Read<float>(obj + 0x70);
        float h1 = Read<uint8_t>(obj + 0x180) * k634 * Read<float>(obj + 0x70);
        if (static_cast<uint16_t>(static_cast<int>(h1 + h2 + Read<float>(0x14097D63C) + sh)) <
            static_cast<uint16_t>(static_cast<int>(h2 + Read<float>(0x14097D638) + sy)))
            return 0;
    }
    return 1;
}
// Four more routines ask FUN_14060FB90 themselves where something is on the unzoomed screen, for its top / bottom edge:
// FUN_140763F70 (every piece of Cyclops's optic blasts: fired from ~500 up, 200 over a floating deck, it ended at once;
// TheSplitScreenGuy 2026-12-26: "optic blast in midair sometimes gets cut off prematurely") and the shared checks FUN_14060FCD0,
// FUN_14060FEE0 and FUN_14060FF40 (23 callers). Their calls come here: the place in the picture as Hero Clash draws it.
extern float g_shiftY;
constexpr uintptr_t kEdgeCheckFns[4][2] = {{0x14060FCD0, 86}, {0x14060FEE0, 81}, {0x14060FF40, 133}, {0x140763F70, 583}};   // (start, size)
void WorldToZoomedScreen(uintptr_t pos, float* s) {
    reinterpret_cast<void (*)(uintptr_t, float*)>(kWorldToScreen)(pos, s);
    if (!g_ffa || !g_dynCam || g_zoom <= 1.001f) return;
    const float w = Read<float>(0x14097D5E8) * 0.5f, h = Read<float>(0x14097D5E4) * 0.5f;
    s[0] = (s[0] - w) / g_zoom + w;
    s[1] = (s[1] - h) / g_zoom + h - g_shiftY * h;
}
uint64_t OnScreenX(uintptr_t obj) {
    uint64_t r = g_onScreenXOrig(obj);
    if (static_cast<uint8_t>(r)) return r;
    int z = ZoomedOnScreen(obj, false);
    return z < 0 ? r : static_cast<uint64_t>(z);
}
uint64_t OnScreenXY(uintptr_t obj) {
    uint64_t r = g_onScreenXYOrig(obj);
    if (static_cast<uint8_t>(r)) return r;
    int z = ZoomedOnScreen(obj, true);
    return z < 0 ? r : static_cast<uint64_t>(z);
}
bool InstallCpuTagGuard() {
    g_cpuTagOrig = reinterpret_cast<CpuTagFn>(EntryDetour(kCpuTag, kCpuTagPrologue, sizeof(kCpuTagPrologue),
                                                          reinterpret_cast<void*>(&CpuTag)));
    return g_cpuTagOrig != nullptr;
}
// - SetAction (Hero Clash only): FUN_140635AD0(rec, action) starts a hero's action. Action 0x1C = leave the
//   screen (tag out / assist recall: jumps up and waits for the partner hand-over). In Hero Clash there is
//   no hand-over, so a hero sent into it hung frozen in the air (seen 2026-11-22: both CPU Gambits at y 137,
//   +0x280 = 0x1C, until time over). While g_ffa a 0x1C request is dropped (the hero keeps its action).
constexpr uintptr_t kSetAction = 0x140635AD0;
constexpr uint8_t kSetActionPrologue[16] = {0x0F, 0xB6, 0x81, 0x80, 0x02, 0x00, 0x00, 0x4C, 0x8B, 0xC9, 0x88, 0x81, 0x81, 0x02, 0x00, 0x00};
using SetActionFn = void (*)(uintptr_t, uint8_t);
SetActionFn g_setActionOrig = nullptr;
// The tag hand-over in FUN_14061F030 (return address 0x14061FDAF; see FighterFrame) has already set the
// partner's +0x00 = 1, +0x170 = 0 (hidden), +0x04 = 1 when it asks for 0x1C, and after it moves the partner
// onto the requester (x / y / z, facing), sets +0x31D = 0x708, +0x18D = 0xFF, clears its inputs and sets
// its order bit in S+0x32542 + side. For a hero that is already fighting all that is undone after the step
// (`UndoHandOver`, from Force): saved here, before those writes.
constexpr uintptr_t kHandOverRet = 0x14061FDAF;
struct HandOver { uintptr_t rec = 0; float pos[3] = {}; uint16_t face174 = 0, b31D = 0; uint8_t face282 = 0, b18D = 0, team42 = 0; };
HandOver g_handOver[6];
int g_handOvers = 0;
void SetAction(uintptr_t rec, uint8_t act) {
    if (g_ffa && act == 0x1C) {
        void* caller = _ReturnAddress();
        static int logged = 0;
        if (logged++ < 10) Log("clash: leave-screen action 0x1C dropped (rec ch %02X, caller %p)", Read<uint8_t>(rec + 1), caller);
        if (reinterpret_cast<uintptr_t>(caller) == kHandOverRet && g_handOvers < 6) {
            HandOver& h = g_handOver[g_handOvers++];
            h.rec = rec;
            memcpy(h.pos, reinterpret_cast<void*>(rec + 0x50), sizeof(h.pos));
            h.face174 = Read<uint16_t>(rec + 0x174);
            h.face282 = Read<uint8_t>(rec + 0x282);
            h.b18D = Read<uint8_t>(rec + 0x18D);
            h.b31D = Read<uint16_t>(rec + 0x31D);
            uintptr_t st = Read<uintptr_t>(game::kStatePtr);
            h.team42 = st ? Read<uint8_t>(st + 0x32542 + Read<uint8_t>(rec + 2)) : 0;
        }
        return;
    }
    g_setActionOrig(rec, act);
}
void UndoHandOver() {
    if (!g_handOvers) return;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        for (int k = 0; k < g_handOvers; k++) {
            HandOver& h = g_handOver[k];
            auto* b = reinterpret_cast<uint8_t*>(h.rec);
            b[0x170] = 1;
            *reinterpret_cast<uint16_t*>(h.rec + 0x31D) = h.b31D;
            memcpy(reinterpret_cast<void*>(h.rec + 0x50), h.pos, sizeof(h.pos));
            *reinterpret_cast<uint16_t*>(h.rec + 0x174) = h.face174;
            b[0x282] = h.face282;
            b[0x18D] = h.b18D;
            if (st) *reinterpret_cast<uint8_t*>(st + 0x32542 + b[2]) = h.team42;
            Log("clash: tag hand-over onto ch %02X undone (stays where it was, visible)", b[1]);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    g_handOvers = 0;
}
bool g_idleBots = false;   // debug "idle on|off" (clash_cmd.txt)
constexpr uintptr_t kRecInput = 0x140634920;
const uintptr_t kRecInputCall[1] = {0x140619906};
extern bool g_ffa;
// Simultaneous select split (TheSplitScreenGuy 2026-11-25: 3 vs 3 with pads on 1P / 3P, 2P stood still in its fight): a
// cell's sides are its two players (input remap: virtual players 1 / 2 = the cell's pair). The game decides a
// side's CPU flag from who joined the whole game, so a cell side whose player has no controller could be
// "human" with no input. Every record of such a side gets +0x6B1 = 1 (the game's CPU plays it), a side with
// a player +0x6B1 = 0 - per cell, after the game's own copy (SimulCpu, called from HeroInput).
bool g_simulCpuLogged[3][2] = {};
void SimulCpu() {
    // Also the Single Hero final match: a team whose survivors all were CPU fighters.
    if (!(simul::SelectSplit() || g_followUp) || !InMatch()) return;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        const int cell = g_followUp ? 2 : simul::LiveMatch();
        for (int side = 0; side < 2; side++) {
            const bool human = SideHasPlayers(side);   // the cell's player of this side (remapped)
            for (int k = 0; k < 3; k++) {
                uintptr_t r = st + game::kCharRecBase + (side + k * 2) * game::kSideBlockStride;
                *reinterpret_cast<uint8_t*>(r + 0x6B1) = human ? 0 : 1;
            }
            if (cell >= 0 && cell < 3 && !g_simulCpuLogged[cell][side]) {
                g_simulCpuLogged[cell][side] = true;
                Log("simultaneous: cell %d side %d is %s", cell + 1, side + 1, human ? "a player" : "the CPU");
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Party Versus team matches (2026-12-26): the game's own copy marks a side as CPU unless the COLLECTION has a controller
// joined for it (machine +0x818 + side * 4 < 0 = none; "Opponent" +0x814 = 0 Human). The Controllers screen seats players
// from the mod's own pads, so a seated team the collection knows no second controller for was played by the CPU, and so
// was a team whose controller had dropped out and come back. A side with a seated, connected player is theirs; an empty
// one keeps the game's value (the CPU helps while the controllers are away). "Opponent" set to CPU by hand is kept.
bool SeatedSides() {
    if (g_mode != Mode::Party || g_ffa || g_followUp || simul::Active() || ArcadeOn() || !InMatch()) return false;
    return selgame::VersusMode() >= 0 && !selgame::TrainingLaunch() && !selgame::HeroClash();   // (Hero Clash / Team Play: HeroInput, per hero)
}
void SeatedSidesHuman() {
    if (!SeatedSides()) return;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr), mach = Read<uintptr_t>(0x140ACD3A0);
        if (!st || !mach || Read<int>(mach + 0x814) != 0) return;
        for (int side = 0; side < 2; side++)
            if (SideHasPlayers(side))
                for (int k = 0; k < 3; k++)
                    *reinterpret_cast<uint8_t*>(st + game::kCharRecBase + (side + k * 2) * game::kSideBlockStride + 0x6B1) = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Solid boxes (custom stage "colliders", TheSplitScreenGuy 2026-12-26: "walls that prevent characters from moving", "also making
// ceilings collidable"), Hero Clash only. The top is a floor (PlatformFloor, no dropping through), the sides are walls
// and the bottom is a ceiling. Each hero stays on the side it was on: walking, dashing, teleporting or being knocked
// through ends at the face; a hero flying from a hit bounces off a wall as off the view's edge (KeepInView). A hero found
// inside one (just appeared, or the box was switched on around it) slides out. Low steps (kStep) are walked up.
// A CPU hero pushing against a wall jumps over it if it can (WallHop): the game's CPU knows no walls and would walk
// against it for ever.
constexpr float kBody = 36.f, kHead = 120.f, kWallJump = 210.f, kWallSuper = 620.f;
constexpr float kSteep = 1.2f;   // a ramp steeper than this (50 degrees) can't be walked up
float g_box[5 * 64]; int g_boxN = 0;   // (x0, x1, bottom y, top y at its middle, slope); customstage PublishPlatforms (game thread)
bool FightPhase();
int g_wallPush[6] = {}, g_wallDir[6] = {}, g_hop[6] = {}; bool g_hopSuper[6] = {};
// Pinball (TheSplitScreenGuy 2026-12-27, Hero Clash): a snapback sends its victim flat across the view, off one wall and into the other,
// then it drops. PinStart (from HitApply) starts it, PinFly steers it, KeepInView / HoldSolids call PinWall at a wall.
struct Pin { int walls = 0; float dir = 0.f, speed = 0.f, y = 0.f, lift = 0.f, x0 = 0.f, len = 1.f, full = 1.f; bool flying = false; uint64_t at = 0; };   // walls = still to hit, 0 = none
Pin g_pin[6];
bool PinWall(int i, uintptr_t r) {   // true = it was a pinball: its speeds are set
    Pin& p = g_pin[i];
    if (!p.walls || !p.flying) return false;
    p.dir = -p.dir;
    p.walls--;
    p.x0 = Read<float>(r + 0x50);
    p.y = Read<float>(r + 0x54);
    p.len = p.full;
    const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
    *reinterpret_cast<uint8_t*>(st + 0x690D) = 3;   // the game's own wall slam: shake, spark, sound
    *reinterpret_cast<uint8_t*>(st + 0x690E) = 1;
    reinterpret_cast<void (*)(uintptr_t, uintptr_t, int, int)>(0x1407491D0)(r, r + 0x50, 1, 8);
    reinterpret_cast<void (*)(uintptr_t)>(0x14060A180)(r);
    *reinterpret_cast<float*>(r + 0x78) = p.walls ? p.dir * p.speed : p.dir * 9.f;
    *reinterpret_cast<float*>(r + 0x84) = 0.f;
    *reinterpret_cast<float*>(r + 0x7C) = p.walls ? 0.5f : 9.f;
    Log("clash: rec%d pinball: wall at %.0f, %d to go (%d frames)", i, Read<float>(r + 0x50), p.walls, int(g_frame - p.at));
    return true;
}
void HoldSolids() {
    static float px[6] = {}, py[6] = {};
    static bool had[6] = {};
    static uint64_t bounced[6] = {};
    if (!g_boxN || !g_ffa || !g_pointFix || !FightPhase() || !selgame::HeroClash()) {
        for (int i = 0; i < 6; i++) { had[i] = false; g_wallPush[i] = g_hop[i] = 0; }
        return;
    }
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        for (int i = 0; i < 6; i++) {
            const uintptr_t r = Rec(st, i);
            const auto* b = reinterpret_cast<uint8_t*>(r);
            if (!b[0]) { had[i] = false; g_wallPush[i] = g_hop[i] = 0; continue; }
            float& x = *reinterpret_cast<float*>(r + 0x50);
            float& y = *reinterpret_cast<float*>(r + 0x54);
            float& vx = *reinterpret_cast<float*>(r + 0x78);
            float& ax = *reinterpret_cast<float*>(r + 0x84);
            float& vy = *reinterpret_cast<float*>(r + 0x7C);
            const float x0 = x, y0 = y;
            const float sinkTo = g_airSink[i] && y < Read<float>(r + 0x574) ? Read<float>(r + 0x574) : kPit;   // (an air attack on its way under the floor counts as on top)
            if (sinkTo > kPit) y = sinkTo;
            bool pushed = false;
            const bool onFloor = b[5] != 3 && vy <= 0.f && std::fabs(y - Read<float>(r + 0x574)) < 1.f;   // (+6 is 0 only while standing, not while walking)
            // Ramps (tilted boxes, TheSplitScreenGuy 2026-12-26: "take a collider box and rotate it"): their top / bottom at a place
            const auto off = [](const float* t, float at) { return t[4] * ((at < t[0] ? t[0] : at > t[1] ? t[1] : at) - (t[0] + t[1]) * 0.5f); };
            const float* ramp = nullptr;   // the ramp it stands on (as of the frame before)
            for (int w = 0; w < g_boxN && had[i]; w++) {
                const float* t = g_box + 5 * w;
                const float* m = g_platD + 2 * (g_platDropN + w);
                if (t[4] != 0.f && px[i] + m[0] >= t[0] && px[i] + m[0] <= t[1] && std::fabs(py[i] + m[1] - t[3] - off(t, px[i] + m[0])) < 3.f) ramp = t;
            }
            for (int w = 0; w < g_boxN; w++) {
                const float* t = g_box + 5 * w;
                // a moving box ("boxesMove"): the hero's last place as seen from the box = where it would be now had it gone along
                const float* m = g_platD + 2 * (g_platDropN + w);
                const float bx = px[i] + m[0], by = py[i] + m[1];
                const float now = off(t, x), was = off(t, bx);
                const float q[4] = {t[0], t[1], t[2] + now, t[3] + now};   // (this box where the hero is)
                const float lo = q[0] - kBody, hi = q[1] + kBody;
                const bool over = x > q[0] && x < q[1];   // its middle is over / under the box itself
                const bool wasAbove = had[i] && by >= t[3] + was - 2.f, wasUnder = had[i] && by + kHead <= t[2] + was + 2.f;
                // through the ceiling or the top in one go: back to where it came from
                // (not when the game itself put it on top: a hero past the edge is at the pit's floor for a frame, then back on the
                // deck; held under the box it stayed there. The Paper Tempest's bow, 2026-12-28. No jump is that fast.)
                if (over && wasUnder && y + kHead > q[2] && !(y >= q[3] - 2.f && y - by > 150.f)) {
                    if (t[4] != 0.f && q[2] - kHead < Read<float>(r + 0x574) - 1.f) { x = px[i]; continue; }   // under a ramp: no room further in
                    if (m[1] < 0.f && q[2] - kHead < Read<float>(r + 0x574) - 1.f) { x = x - lo < hi - x ? (std::max)(x - 14.f, lo) : (std::min)(x + 14.f, hi); continue; }   // it comes down on a standing hero: out sideways
                    y = q[2] - kHead;
                    if (vy > 0.f) vy = 0.f;
                    continue;
                }
                if (over && wasAbove && t[4] != 0.f) {   // on a ramp: along its surface
                    const bool on = t == ramp && vy <= 0.f;
                    if (on && onFloor && std::fabs(t[4]) > kSteep && now > was) { x = px[i]; y = t[3] + was; continue; }   // too steep
                    if (y < q[3] || (on && (onFloor || vy == 0.f) && y - q[3] <= kStep + 8.f)) y = q[3];
                    continue;
                }
                if (over && wasAbove && y < q[3] - 2.f) { y = q[3]; continue; }
                int side = 0;   // -1 = belongs left of it, 1 = right
                if (had[i] && !wasAbove && !wasUnder) side = bx <= lo + 1.f ? -1 : bx >= hi - 1.f ? 1 : 0;
                if (y >= q[3] - 2.f || y + kHead <= q[2] + 2.f) continue;   // above it / under it
                if (side < 0 ? x <= lo : side > 0 ? x >= hi : x <= lo || x >= hi) continue;
                // the ramp under it leads up to this one's top: no wall
                if (ramp && t != ramp && q[3] <= ramp[3] + std::fabs(ramp[4]) * (ramp[1] - ramp[0]) * 0.5f + kStep && (ramp[4] > 0.f ? std::fabs(q[0] - ramp[1]) : std::fabs(q[1] - ramp[0])) < 2.f * kBody) {
                    if (over && q[3] - y <= kStep + 8.f) y = q[3];
                    continue;
                }
                const bool grounded = onFloor;
                if (grounded && q[3] - y <= kStep) { if (over) y = q[3]; continue; }   // a low step: no wall; up onto it once the middle is over it (its floor starts there)
                // A move that carries it along just over the ground (hurricane kick) goes up low steps too, a jump passes a low edge
                if (b[5] != 3 && vy > -3.f && q[3] - y <= kStep) { if (over && vy <= 0.f) y = q[3]; continue; }
                if (side) {
                    const bool flying = b[5] == 3 && (y > 1.f || b[0x280] == 0x20);
                    if (flying && (side < 0 ? vx > 0.5f : vx < -0.5f) && g_frame - bounced[i] > 20) {
                        if (!PinWall(i, r)) {
                            vx = -vx * 0.8f; ax = -ax;
                            if (vy < 6.f) vy = 6.f;
                        }
                        bounced[i] = g_frame;
                        static int logged = 0;
                        if (logged++ < 20) Log("clash: rec%d (ch %02X) bounced off solid %d", i, b[1], w + 1);
                    }
                    x = side < 0 ? lo : hi;
                    if (grounded && q[3] - y <= kWallSuper) { pushed = true; g_wallDir[i] = -side; g_hopSuper[i] = q[3] - y > kWallJump; }
                } else if (over && q[3] - y < 40.f) {
                    y = q[3];
                } else {
                    const float step = 14.f;   // out of the nearer face
                    if (x - lo < hi - x) x = x - step > lo ? x - step : lo;
                    else x = x + step < hi ? x + step : hi;
                }
            }
            g_wallPush[i] = pushed ? g_wallPush[i] + 1 : g_wallPush[i] > 0 ? g_wallPush[i] - 1 : 0;
            if (x != x0 || (y != y0 && y != sinkTo)) {
                static int logged = 0;
                if (logged++ < 40) Log("clash: rec%d (ch %02X) held by a solid box: %.0f, %.0f -> %.0f, %.0f", i, b[1], x0, y0, x, y);
            }
            px[i] = x; py[i] = y; had[i] = true;
            if (sinkTo > kPit && y == sinkTo) y = y0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
bool BoxAt(float x, float y) {
    for (int w = 0; w < g_boxN; w++) {
        const float* t = g_box + 5 * w;
        if (x <= t[0] - kBody || x >= t[1] + kBody) continue;
        const float up = t[4] * ((x < t[0] ? t[0] : x > t[1] ? t[1] : x) - (t[0] + t[1]) * 0.5f);
        if (t[3] + up > y + kStep && t[2] + up < y + kHead) return true;
    }
    return false;
}
float FreeX(float x, float y) {
    if (!BoxAt(x, y)) return x;
    for (float d = 4.f; d < 2000.f; d += 4.f) {
        if (!BoxAt(x - d, y)) return x - d;
        if (!BoxAt(x + d, y)) return x + d;
    }
    return x;
}
float StartX(float x, float y, float from) {
    for (int w = 0; w < g_boxN; w++) {
        const float* t = g_box + 5 * w;
        if (t[3] <= y + kWallSuper || t[2] >= y + kHead) continue;
        const float lo = t[0] - kBody, hi = t[1] + kBody;
        if (from <= lo && x > lo) x = lo; else if (from >= hi && x < hi) x = hi;
    }
    if (!BoxAt(x, y)) return x;
    for (float d = 4.f; d < 2000.f; d += 4.f) {   // towards the middle first
        const float in = x < from ? x + d : x - d;
        if ((x < from ? in <= from : in >= from) && !BoxAt(in, y)) return in;
    }
    return FreeX(x, y);
}
float GroundAt(uintptr_t rec, float x, float y) {
    float g = g_platOwn[0] || g_platOwn[1] ? 0.f : Read<float>(rec + 0x574);
    if (g > 1.f || g < -1.f) g = 0.f;
    if (HoleAt(x)) g = kPit;
    for (int p = 0; p < g_platN; p++) {
        const float* q = g_plat + 3 * p;
        const float t = PlatY(p, x);
        if (x >= q[0] && x <= q[1] && t <= y + kStep && t > g) g = t;
    }
    return g;
}
// Something to stand on at x, no higher than y (a step more): its height, kPit = nothing (or a kill box on it).
float Support(float x, float y) {
    float g = HoleAt(x) ? kPit : 0.f;
    for (int p = 0; p < g_platN; p++) {
        if (g_holoReal && (p == g_holoP || (g_anyGo && g_platGo[p]))) continue;
        const float* q = g_plat + 3 * p;
        const float t = PlatY(p, x);
        if (x >= q[0] && x <= q[1] && t <= y + kStep && t > g) g = t;
    }
    return g > kPit && KillAt(x, g + 1.f) ? kPit : g;
}
// Moves a place to the nearest one a hero can stand on, when there is a pit (2026-12-26): straight up onto what is there, else
// beside it, a little in from the edge.
void Footing(float& x, float& y) {
    if (!g_killN && !g_noFloor) return;
    const RealGround real;
    if (const float g = Support(x, y); g > kPit) { y = g; return; }
    auto at = [](float px, float* out) {
        float low = 1e9f;
        if (!HoleAt(px) && !KillAt(px, 1.f) && !BoxAt(px, 0.f)) low = 0.f;
        for (int p = 0; p < g_platN; p++) {
            const float t = PlatY(p, px);
            if (p != g_holoP && px >= g_plat[3 * p] && px <= g_plat[3 * p + 1] && t < low && !KillAt(px, t + 1.f) && !BoxAt(px, t)) low = t;
        }
        *out = low;
        return low < 1e8f;
    };
    for (float d = 0.f; d < 4000.f; d += 8.f) for (const float s : {-1.f, 1.f}) {
        const float px = x + s * d;
        float h, e;
        if (!at(px, &h) || (d > 0.f && !at(px + s * 60.f, &e))) continue;
        x = px; y = h;
        return;
    }
}
// "Sticky edges" (TheSplitScreenGuy 2026-12-26: "so that players can't just walk off an edge, they either have to jump off it or get
// hit off it"): a hero standing on such a platform / box, or on the floor beside such a pit, is held at the last place it stood
// on when a step, dash, push or ground move takes it past the edge. In the air, hit or thrown: free. Steps up to kStep are walked.
// Many dashes (action 0A forward, 0B back) are a low hop, never over 42: held too, a jump out of the dash is not.
void StickyEdges() {
    static float px[6] = {}, py[6] = {}; static bool had[6] = {}, told[6] = {};
    if (!g_sticky || !g_ffa || !g_pointFix || !FightPhase() || !selgame::HeroClash()) { for (bool& h : had) h = false; return; }
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        for (int i = 0; i < 6; i++) {
            const uintptr_t r = Rec(st, i);
            const auto* b = reinterpret_cast<const uint8_t*>(r);
            float& x = *reinterpret_cast<float*>(r + 0x50);
            float& y = *reinterpret_cast<float*>(r + 0x54);
            if (!b[0] || b[5] == 2 || b[5] == 3 || Read<uint16_t>(r + game::kCharHealth) == 0) { had[i] = false; continue; }
            px[i] += g_carry[2 * i]; py[i] += g_carry[2 * i + 1];
            if (had[i] && x != px[i] && std::fabs(x - px[i]) < 200.f) {
                const float s = Support(px[i], py[i]);   // what it stood on
                const bool hop = b[5] == 0 && (b[0x280] == 0x0A || b[0x280] == 0x0B) && py[i] > s - 1.5f && py[i] < s + 60.f && y < s + 60.f;
                if ((hop || (std::fabs(py[i] - s) < 1.5f && y < s + 1.5f)) && Support(x, s) < s - kStep) {
                    bool hold = false;
                    for (int p = 0; p < g_platN && !hold; p++)
                        hold = (g_platSticky[p] & 1) && p != g_platDrop[i] && px[i] >= g_plat[3 * p] && px[i] <= g_plat[3 * p + 1] && std::fabs(PlatY(p, px[i]) - s) < 1.f;
                    if (!hold && std::fabs(s) < 1.f)
                        for (int k = 0; k < g_killN && !hold; k++) hold = g_killSticky[k] && g_kill[5 * k + 2] < -1.f && x >= g_kill[5 * k] && x <= g_kill[5 * k + 1];
                    if (hold) {
                        static int logged = 0;
                        if (!told[i] && logged++ < 40) Log("clash: rec%d (ch %02X) held at a sticky edge: %.0f, %.0f", i, b[1], px[i], s);
                        told[i] = true;
                        x = px[i];
                        if (!hop || y < s) y = s;
                        *reinterpret_cast<float*>(r + 0x78) = 0.f;
                        if (Read<float>(r + 0x7C) < 0.f) *reinterpret_cast<float*>(r + 0x7C) = 0.f;
                    } else told[i] = false;
                } else told[i] = false;
            }
            px[i] = x; py[i] = y; had[i] = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Every frame: whoever touches a kill box is K.O.'d and leaves the field at once (Lives() brings it back). In a pit the floor beside
// it is a wall. Nobody left to fight, or the round is over: put back on its feet instead, the winner never falls.
bool g_ownKo[6];   // the last drop to 0 health was no hit (a kill box, a fall, a test command): +0x250 says nothing about it (Stats)
// Nobody is under the hologram floor; up on the deck, nobody is left inside a box.
void HoloCarry() {
    if (g_holoT < 0.0 || !g_ffa || !g_pointFix || !FightPhase()) return;
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        for (int i = 0; st && i < 6; i++) {
            const uintptr_t r = Rec(st, i);
            if (!Read<uint8_t>(r)) continue;
            float& x = *reinterpret_cast<float*>(r + 0x50);
            float& y = *reinterpret_cast<float*>(r + 0x54);
            if (y < g_holoY && (g_noFloor || HoleAt(x))) y = g_holoY;
            if (g_holoSettle && BoxAt(x, y)) {
                const float x0 = x, y0 = y;
                x = FreeX(x, y);
                Log("clash: rec%d was inside a box of the new stage: %.0f, %.0f -> %.0f", i, x0, y0, x);
            }
        }
        g_holoSettle = false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
void KillPits() {
    static float px[6] = {}, py[6] = {}, drop[6] = {}, qx[6] = {}, qy[6] = {}, sx[6] = {}, sy[6] = {}; static bool had[6] = {}; static uint64_t at = 0;
    static int stood[6] = {}, level[6] = {};
    if (g_frame != at) {   // the speeds of the last frame it moved in (x and y may move in different passes, and some frames move nothing:
        at = g_frame;      // a jump then looked like level flight and was let over the gap, Loftstone Reach 2026-12-27)
        for (int i = 0; i < 6; i++) {
            const float dx = px[i] - qx[i], dy = py[i] - qy[i];
            if (dx != 0.f || dy != 0.f) { sx[i] = dx; sy[i] = dy; stood[i] = 0; level[i] = std::fabs(dy) < 0.3f ? level[i] + 1 : 0; }
            else if (++stood[i] > 3) { sx[i] = sy[i] = 0.f; level[i] = 0; }
            qx[i] = px[i]; qy[i] = py[i];
        }
    }
    if ((!g_killN && !g_noFloor) || !g_ffa || !g_pointFix || !InMatch() || !selgame::HeroClash()) { for (bool& h : had) h = false; return; }
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        const int ph = st ? Read<uint8_t>(st + 0x324E0) : 0;
        if (ph < 4) { for (bool& h : had) h = false; return; }
        for (int i = 0; i < 6; i++) {
            const uintptr_t r = Rec(st, i);
            auto* b = reinterpret_cast<uint8_t*>(r);
            if (!b[0]) { had[i] = false; continue; }
            float& x = *reinterpret_cast<float*>(r + 0x50);
            float& y = *reinterpret_cast<float*>(r + 0x54);
            if (had[i] && y < -2.f && !HoleAt(x) && HoleAt(px[i])) { x = px[i]; *reinterpret_cast<float*>(r + 0x78) = 0.f; }
            // Moves done on the ground snap to the floor height, or go down 400 units a frame (Guile's walking hyper): past the edge
            // the hero was gone at once. It falls. (Real falls are 73 a frame at most, being thrown 109.)
            // This runs more than once a frame: a pass in which nothing moved keeps the speed (2026-12-26: Guile hung there for 5 s).
            if (had[i] && ph == 4 && py[i] > kVoidY && (y <= kPit + 1.f || (b[5] != 2 && py[i] - y > 90.f))) {
                if (const float g = Support(x, py[i]); g > kPit) { if (y < g) y = g; drop[i] = 0.f; }   // through the ground's edge: on it
                else { drop[i] = (std::min)(drop[i] + 1.1f, 26.f); y = py[i] - drop[i]; }
            } else if (!had[i] || ph != 4 || y != py[i] || Support(x, y) > kPit) drop[i] = 0.f;
            // A CPU hero's own jumps and rushing moves end at the edge (first test: half of all falls were specials straight off
            // the island); a hit still knocks it over, and it may cross a gap that has something to land on. Players: as they like.
            if (had[i] && ph == 4 && b[5] != 3 && b[5] != 2 && !input::Connected(TeamPlayer(i & 1, i >> 1)) && std::fabs(x - px[i]) < 200.f &&
                Support(x, y) <= kPit && Support(px[i], y) > kPit) {
                const float d = x > px[i] ? 1.f : -1.f;
                bool land = false;
                // It has to get there as it flies now: a normal jump can't be steered (Loftstone Reach, 2026-12-27: half of all falls were
                // jumps that came down short of the next piece). Flying level is let through.
                const float v = (std::max)(std::fabs(sx[i]), std::fabs(x - px[i]) < 40.f ? std::fabs(x - px[i]) : 0.f), up = sy[i];
                for (float g = 40.f; g <= 620.f && !land; g += 20.f) {
                    const float s = Support(px[i] + d * g, y + 150.f);
                    if (s <= kPit || Support(px[i] + d * (g + 60.f), y + 150.f) <= kPit) continue;
                    const float q = up * up + 2.2f * (y - s);   // (gravity ~1.1 a frame)
                    land = (level[i] >= 2 && y - s > 60.f) || (q > 0.f && (up > 0.f || y > s) && g <= v * (up + std::sqrt(q)) / 1.1f);
                    break;
                }
                static int logged = 0;
                if (logged < 40) { logged++; Log("clash: rec%d (CPU) at an edge %.0f, %.0f, speed %.1f, %.1f: %s", i, x, y, v, up, land ? "gets across" : "held"); }
                if (!land) {   // back onto the edge, on top of it: 1.1 under it was no ground, the move never landed (Guile stood there 14 s)
                    x = px[i]; drop[i] = 0.f;
                    if (const float g = Support(x, y); y < g) { y = g; if (Read<float>(r + 0x7C) < 0.f) *reinterpret_cast<float*>(r + 0x7C) = 0.f; }
                }
            }
            px[i] = x; py[i] = y; had[i] = true;
            if (!KillAt(x, y) || (Read<uint16_t>(r + game::kCharHealth) == 0 && ph != 4)) continue;
            bool foe = false;   // somebody else is still in it
            for (int j = 0; j < 6; j++)
                if (!selgame::SameSide(i, j) && selgame::ClashSeat(j) && (Read<uint16_t>(Rec(st, j) + game::kCharHealth) > 0 || selgame::ClashLivesLeft(j) > 0)) foe = true;
            const bool alive = Read<uint16_t>(r + game::kCharHealth) > 0;
            if (alive && (ph != 4 || !foe)) {
                float nx = x, ny = 0.f;
                Footing(nx, ny);
                Log("clash: rec%d fell with nobody left to fight: back at %.0f, %.0f", i, nx, ny);
                x = px[i] = nx; y = py[i] = ny;
                *reinterpret_cast<float*>(r + 0x78) = *reinterpret_cast<float*>(r + 0x7C) = 0.f;
                continue;
            }
            Log("clash: rec%d (ch %02X%s) in a kill box at %.0f, %.0f%s", i, b[1], b[0x6B1] ? ", CPU" : "", x, y, alive ? ": K.O." : " (already K.O.'d)");
            *reinterpret_cast<uint16_t*>(r + game::kCharHealth) = 0;
            *reinterpret_cast<uint16_t*>(r + game::kCharRedHealth) = 0;
            if (alive) g_ownKo[i] = true;
            reinterpret_cast<void (*)(uintptr_t)>(0x140624BE0)(r);   // off the field (as ClearKoed)
            had[i] = false;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Guile's rushing hyper (action 15, "in the air" at floor height) only ends when it hits somebody or runs out of screen. Held in
// place - a CPU Guile at a pit's edge (KillPits), a solid box, another Guile rushing at him - it never did: he stood there with
// his arms up for half a minute (2026-12-26, six Guiles on Underspire). Half a second in one place: back to neutral, where he is.
void EndHeldRush() {
    static float px[6] = {}; static int still[6] = {}; static uint64_t at = 0;
    if (!g_ffa || !g_pointFix || !FightPhase() || !selgame::HeroClash()) { for (int& n : still) n = 0; return; }
    if (g_frame == at) return;   // (Force runs more than once a frame)
    at = g_frame;
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st || Read<uint8_t>(st + 0x324E6) != 0) return;   // a hyper's freeze: nobody moves
        for (int i = 0; i < 6; i++) {
            const uintptr_t r = Rec(st, i);
            auto* b = reinterpret_cast<uint8_t*>(r);
            const float x = Read<float>(r + 0x50), y0 = Read<float>(r + 0x54);
            const float y = Support(x, y0);   // (not +0x574: during this move it is "no floor" every 5th frame)
            const bool rush = b[0] && b[1] == 0x02 && b[5] == 0 && b[6] == 2 && b[0x280] == 0x15 && !b[0x310] && Read<uint16_t>(r + game::kCharHealth) > 0 &&
                              std::fabs(y0 - y) < 2.f;
            still[i] = rush && std::fabs(x - px[i]) < 0.5f ? still[i] + 1 : 0;
            px[i] = x;
            if (still[i] < 30) continue;
            still[i] = 0;
            *reinterpret_cast<uint32_t*>(r + 4) = 1;   // the neutral entry, as ReturnParked
            reinterpret_cast<void (*)(uintptr_t)>(0x140623680)(r);
            b[0] = 1; b[4] = 1; b[5] = 0;
            reinterpret_cast<void (*)(uintptr_t, uint8_t)>(0x140635AD0)(r, 0);
            b[0x170] = 1;
            *reinterpret_cast<float*>(r + 0x50) = x;
            *reinterpret_cast<float*>(r + 0x54) = y;
            static int logged = 0;
            if (logged++ < 40) Log("clash: rec%d (ch 02) held in his rush at %.0f, %.0f: ended", i, x, y);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// The CPU knows no pits either: at an edge it jumps over a gap it can clear, else turns back; in the air it steers for
// the nearest thing to stand on. Its pad word, 0 = the game's CPU plays on.
uint32_t PitGuard(uintptr_t r, int i) {
    static float lastX[6] = {}, lastY[6] = {};
    static int hold[6] = {}, dir[6] = {}, air[6] = {}; static bool super[6] = {};
    const auto* b = reinterpret_cast<const uint8_t*>(r);
    const float x = Read<float>(r + 0x50), y = Read<float>(r + 0x54), dx = x - lastX[i], dy = y - lastY[i];
    lastX[i] = x; lastY[i] = y;
    if ((!g_killN && !g_noFloor) || !FightPhase() || !selgame::HeroClash() || !b[0] || b[5] == 3 || b[5] == 2 || Read<uint16_t>(r + game::kCharHealth) == 0) { hold[i] = air[i] = 0; return 0; }
    auto word = [](int d) { return uint32_t(d > 0 ? game::kRight : game::kLeft); };
    const RealGround real;   // (the Danger Room's hologram floor is no ground to stay on)
    const bool ground = std::fabs(y - Read<float>(r + 0x574)) < 1.f;
    if (air[i] > 0) {   // the jump over the gap: crouch / let go, up, then steer
        const int t = 34 - air[i]--;
        if (t < 3) return super[i] ? uint32_t(game::kDown) : 0x80000000u;
        if (t < 10) return game::kUp | word(dir[i]);
        if (!ground) return word(dir[i]);
        air[i] = 0;
    }
    if (!ground) {
        // (2026-12-27, Loftstone Reach: they braked 88 ahead of an edge, a hero at full speed needs some 106 to stop in the air, and
        // turned back over a gap they would have cleared)
        const float v = std::fabs(dx) < 40.f ? std::fabs(dx) : 0.f;
        const int go = v < 0.5f ? 0 : dx > 0.f ? 1 : -1;
        if (Support(x, y) > kPit && Support(x + float(go) * (2.f * v * v + 20.f), y) > kPit) return 0;
        if (v > 2.f && std::fabs(dy) < 60.f) {   // does it get across as it flies now? (gravity in a super jump: ~1.0 a frame)
            bool gap = Support(x, y) <= kPit;
            for (float g = 20.f; g <= 620.f; g += 20.f) {
                const float s = Support(x + float(go) * g, y + 40.f);
                if (s <= kPit) { gap = true; continue; }
                if (!gap || Support(x + float(go) * (g + 40.f), y + 40.f) <= kPit) continue;
                const float fall = y - s;
                if (fall > 0.f && g + 20.f <= v * (dy + std::sqrt(dy * dy + 2.2f * fall)) / 1.1f) return word(go);
                break;
            }
        }
        for (float d = 0.f; d < 1500.f; d += 20.f) for (const int s : {-1, 1})
            if (Support(x + s * d, y + 40.f) > kPit && Support(x + s * (d + 40.f), y + 40.f) > kPit) return word(d < 20.f ? (dx > 0.f ? -1 : 1) : s);
        return 0;
    }
    if (g_anyGo && Support(x, y) <= kPit) {
        static int logged = 0; static uint64_t at[6] = {};
        if (g_frame - at[i] > 300 && logged < 24) { logged++; Log("clash: rec%d (CPU) leaves a floor that is about to go, %.0f", i, x); }
        at[i] = g_frame;
    }
    if ((g_holoT >= 0.0 || g_anyGo) && Support(x, y) <= kPit)
        for (float d = 20.f; d < 1500.f; d += 20.f) for (const int s : {-1, 1})
            if (Support(x + s * d, y + 40.f) > kPit && Support(x + s * (d + 60.f), y + 40.f) > kPit) {
                if (!g_anyGo || d < 160.f || b[5] != 0) return word(s);
                dir[i] = s; air[i] = 34; super[i] = d > 320.f;   // (far off: walking takes too long, some 200 units a second)
                return super[i] ? uint32_t(game::kDown) : 0x80000000u;
            }
    if (hold[i] > 0) { hold[i]--; if (Support(x + dir[i] * 90.f, y) > kPit) return word(dir[i]); hold[i] = 0; }
    if (std::fabs(dx) < 0.5f || std::fabs(dx) > 40.f) return 0;
    const int d = dx > 0.f ? 1 : -1;
    const float ahead = 50.f + std::fabs(dx) * 8.f;
    if (Support(x + d * ahead * 0.5f, y) > kPit && Support(x + d * ahead, y) > kPit) return 0;
    for (float g = ahead; g <= 620.f; g += 20.f)
        if (Support(x + d * g, y + 150.f) > kPit && Support(x + d * (g + 60.f), y + 150.f) > kPit) {
            dir[i] = d; air[i] = 34; super[i] = g > 240.f;
            static int logged = 0;
            if (logged++ < 20) Log("clash: rec%d (CPU) %s over a pit", i, super[i] ? "super jumps" : "jumps");
            return super[i] ? uint32_t(game::kDown) : 0x80000000u;
        }
    dir[i] = -d; hold[i] = 18;
    static int logged = 0;
    if (logged++ < 20) Log("clash: rec%d (CPU) turns back at an edge, %.0f", i, x);
    return word(-d);
}
// Where a hero may come back into the fight (floor level): not behind a wall nobody can jump over, seen from the living hero
// nearest to that place, and not inside a box (2026-12-26: two came back outside a closed gate).
float ReentryX(uintptr_t st, int i, float want) {
    if (!g_boxN || !selgame::HeroClash()) return want;
    float from = want, best = 1e9f;
    for (int j = 0; j < 6; j++) {
        if (j == i || !Read<uint8_t>(Rec(st, j)) || Read<uint16_t>(Rec(st, j) + game::kCharHealth) == 0) continue;
        const float jx = Read<float>(Rec(st, j) + 0x50);
        if (std::fabs(jx - want) < best) { best = std::fabs(jx - want); from = jx; }
    }
    float x = want;
    for (int pass = 0; pass < 4; pass++) for (int w = 0; w < g_boxN; w++) {
        const float* t = g_box + 5 * w;
        const float rise = std::fabs(t[4]) * (t[1] - t[0]) * 0.5f, q[4] = {t[0], t[1], t[2] - rise, t[3] + rise};   // (a ramp: its lowest and highest point)
        if (q[2] >= kHead || q[3] <= kStep) continue;   // room under it / a low step
        const float lo = q[0] - kBody, hi = q[1] + kBody;
        const bool inside = x > lo && x < hi, high = q[3] > kWallSuper;
        if (from <= (lo + hi) * 0.5f) { if (inside || (high && x >= hi)) x = lo; }
        else if (inside || (high && x <= lo)) x = hi;
    }
    if (x != want) Log("clash: rec%d comes back at %.0f, not %.0f (solid boxes)", i, x, want);
    return x;
}
// The CPU hero's pad word for a hop over the wall in front of it (as pad bits), 0 = the game's CPU plays on.
uint32_t WallHop(int i) {
    if (!g_hop[i]) {
        if (g_wallPush[i] < 25) return 0;
        g_wallPush[i] = 0; g_hop[i] = 34;
        static int logged = 0;
        if (logged++ < 20) Log("clash: rec%d (CPU) %s over a wall", i, g_hopSuper[i] ? "super jumps" : "jumps");
    }
    const int t = 34 - g_hop[i]--;
    const uint32_t to = g_wallDir[i] > 0 ? game::kRight : game::kLeft;
    if (t < 3) return g_hopSuper[i] ? uint32_t(game::kDown) : 0x80000000u;   // (0x80000000: no button, but ours)
    return t < 10 ? game::kUp | to : to;
}
void HeroInput() {
    reinterpret_cast<void (*)()>(kRecInput)();
    SimulCpu();
    SeatedSidesHuman();
    if (!g_ffa || !g_pointFix || !InMatch()) return;
    static uint16_t prev[6] = {};
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        for (int i = 0; i < 6; i++) {
            uintptr_t r = st + game::kCharRecBase + i * game::kSideBlockStride;
            int pl = TeamPlayer(i & 1, i >> 1);
            if (!input::Connected(pl)) {
                // Debug "idle": heroes without a pad stand still (no CPU, no input) instead of playing as bots.
                *reinterpret_cast<uint8_t*>(r + 0x6B1) = g_idleBots ? 0 : 1;
                const uint32_t wall = g_idleBots ? 0 : WallHop(i);
                if (const uint32_t hop = g_idleBots ? 0 : wall ? wall : PitGuard(r, i)) {   // over the wall in its way (the same words as a pad's, below)
                    const auto* tb = reinterpret_cast<const uint32_t*>(0x140A4F780);
                    uint32_t cv = 0;
                    for (int k = 0; k < 12; k++) if (hop & 0xFFFF & tb[k * 2]) cv |= tb[k * 2 + 1];
                    const uint16_t c = static_cast<uint16_t>(cv);
                    const uint16_t w[4] = {c, prev[i], static_cast<uint16_t>(c & ~prev[i]), static_cast<uint16_t>(prev[i] & ~c)};
                    memcpy(reinterpret_cast<void*>(r + 0x668), w, sizeof(w));
                    memcpy(reinterpret_cast<void*>(r + 0x67C), w, sizeof(w));
                    *reinterpret_cast<uint8_t*>(r + 0x6B1) = 0;
                    prev[i] = c;
                    continue;
                }
                if (g_idleBots) memset(reinterpret_cast<void*>(r + 0x668), 0, 8);
                prev[i] = 0;
                continue;
            }
            // The pad word (as the collection's cur[]) -> the game's word, as FUN_140048630 converts it:
            // 12 (mask, bits) u32 pairs at 0x140A4F780 (e.g. LP 0x8000 -> 0x0200, right 0x20 -> 0x0400).
            uint32_t pad = onebtn::Filter(pl, r, input::Word(pl), input::OneButton(pl), g_frame);   // (one-button moves)
            const auto* tbl = reinterpret_cast<const uint32_t*>(0x140A4F780);
            uint32_t conv = 0;
            for (int k = 0; k < 12; k++) if (pad & tbl[k * 2]) conv |= tbl[k * 2 + 1];
            uint16_t cur = static_cast<uint16_t>(conv);
            static int chk = 0;   // format check: the side word the game built from the same pad
            if (i == 0 && cur && chk < 6) {
                chk++;
                Log("clash: input check rec0 pad %08X -> %04X, side word %04X", pad, cur, Read<uint16_t>(st + 0x3C66));
            }
            uint16_t w[4] = {cur, prev[i], static_cast<uint16_t>(cur & ~prev[i]), static_cast<uint16_t>(prev[i] & ~cur)};
            memcpy(reinterpret_cast<void*>(r + 0x668), w, sizeof(w));
            memcpy(reinterpret_cast<void*>(r + 0x67C), w, sizeof(w));
            *reinterpret_cast<uint8_t*>(r + 0x6B1) = 0;
            prev[i] = cur;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
void Recall(uintptr_t a, uintptr_t b, uintptr_t c) {
    using Fn = void (*)(uintptr_t, uintptr_t, uintptr_t);
    if (!g_pointFix) reinterpret_cast<Fn>(kRecall)(a, b, c);
}
// - CamUpdate: the tail jump `JMP FUN_14061CE90` (per-frame camera update) in the camera dispatcher at
//   0x14061CAE9: after the game's update, the Hero Clash camera lock (position, look-at, height, edges).
constexpr uintptr_t kCamUpdate = 0x14061CE90;
const uintptr_t kCamUpdateJmp[1] = {0x14061CAE9};
void CamLock();
void CamUpdate() {
    reinterpret_cast<void (*)()>(kCamUpdate)();
    CamLock();
}
// - HitPass: the 2 `CALL FUN_1406219A0(side)` in FUN_140621690 (0x14062182F side 0, 0x140621839 side 1):
//   attackers in side s's hit list vs targets in side s^1's list. Hit lists: S+0x2EEE8 + (side*0x5E + n)*8
//   (object pointers, max 94), counts S+0x2F4C8 + side; object +0x230 = owner fighter 0..5 (projectiles:
//   their owner). Free-for-all: for each owner k, list 0 = k's objects, list 1 = everybody else's, then the
//   game's own pass runs (side 0): every hero can hit every other hero, nobody hits themself. The lists
//   are put back afterwards (proximity guard and the end of FUN_140621690 read them).
constexpr uintptr_t kHitPass = 0x1406219A0;
const uintptr_t kHitPassCalls[2] = {0x14062182F, 0x140621839};
bool g_ffa = false;   // Hero Clash: free-for-all hits
bool OwnInput() { return g_ffa && g_pointFix; }
void HitPassFfa(uintptr_t st) {
    using Fn = void (*)(int);
    auto* cnt = reinterpret_cast<int8_t*>(st + 0x2F4C8);
    auto* lst = reinterpret_cast<uintptr_t*>(st + 0x2EEE8);   // [side * 0x5E + n]
    uintptr_t all[2 * 0x5E];
    int n = 0;
    int8_t c0 = cnt[0], c1 = cnt[1];
    uintptr_t save[2 * 0x5E];
    memcpy(save, lst, sizeof(save));
    for (int s = 0; s < 2; s++)
        for (int i = 0; i < (s ? c1 : c0) && i < 0x5E; i++) all[n++] = lst[s * 0x5E + i];
    // Team Play (item 27), Boss Clash: a teammate's objects are not targets
    for (int k = 0; k < 6; k++) {
        int na = 0, nb = 0;
        for (int i = 0; i < n; i++) {
            uint8_t owner = *reinterpret_cast<uint8_t*>(all[i] + 0x230);
            if (owner == k) { if (na < 0x5E) lst[na++] = all[i]; }
            else if (owner < 6 && selgame::SameSide(owner, k)) continue;
            else if (nb < 0x5E) lst[0x5E + nb++] = all[i];
        }
        if (!na || !nb) continue;
        cnt[0] = static_cast<int8_t>(na);
        cnt[1] = static_cast<int8_t>(nb);
        reinterpret_cast<Fn>(kHitPass)(0);
        // A big boss's own body in a hyper (a catch, a punch that starts it): also with the box at every height below, down to the
        // normal size, so it doesn't go over the heads (see GrabReach). His projectiles stay as they look.
        const uintptr_t me = Rec(st, k);
        if (k == g_bigRec && g_bigNow > 1.f && Read<uint8_t>(me + 0x280) == 0x1D) {
            bool in = false;
            for (int i = 0; i < na && !in; i++) in = lst[i] == me;
            if (in) {
                lst[0] = me; cnt[0] = 1;
                float* sy = reinterpret_cast<float*>(me + 0x70);
                const float full = *sy;
                for (int j = 3; j >= 0 && !Read<uint8_t>(me + 0x22A); j--) { *sy = 1.f + (full - 1.f) * j / 4.f; reinterpret_cast<Fn>(kHitPass)(0); }
                *sy = full;
            }
        }
    }
    memcpy(lst, save, sizeof(save));
    cnt[0] = c0;
    cnt[1] = c1;
}
void HitPass(int side) {
    using Fn = void (*)(int);
    if (!g_ffa || !g_pointFix) { reinterpret_cast<Fn>(kHitPass)(side); return; }
    if (side != 0) return;   // one free-for-all pass covers both teams
    g_hurtNow = false;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (st) HitPassFfa(st);
        if (st && selgame::HeroClash()) HurtHits(st);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// - Judge: round judge FUN_140626FE0(team table) = team-phase-4 handler (phase table 0x140A6FA10, entry
//   [4] at 0x140A6FA30), every fight frame: sums each team's health (records +0x578); a team at 0 loses
//   (table +0x5E = the WINNING side, 0xFF = draw, FUN_1406277B0 ends the round); at time-over the bigger sum wins.
//   Free-for-all: while 2+ heroes stand, a wiped team must not end the round - one of its KO'd heroes
//   gets 1 health only during the judge's call. With 1 hero left the game's own ending runs.
constexpr uintptr_t kJudge = 0x140626FE0, kJudgeSlot = 0x140A6FA30;
// Lives (future-work item 21, settings row "Lives" 2..5): a hero with lives left is still in the game while it
// waits to come back, so the judge sees scores instead of health during its call: out = 0, in the game = 1, the
// best one (most lives x 144 + health) = 1000. At time over the best hero's team wins. With 1 hero left the real
// health values go to the game's own ending.
// 2026-12-27 (TheSplitScreenGuy: the match ended with 3P and 5P still in): all heroes left can be on the same hidden side (1P 3P 5P /
// 2P 4P 6P); the other side is then wiped although nobody has won. In a free-for-all one of its heroes counts 1 too. The
// last hero left can also be waiting to come back (health 0): the round goes on until it stands again, else it is a draw.
bool JudgeLives(uintptr_t st, uintptr_t tbl) {
    if (!st || selgame::ClashLives() <= 1) return false;
    uint16_t hp[6];
    int in = 0, best = -1, bestScore = -1;
    for (int i = 0; i < 6; i++) {
        hp[i] = Read<uint16_t>(Rec(st, i) + game::kCharHealth);
        const int left = selgame::ClashLivesLeft(i);
        if (hp[i] == 0 && left <= 0) continue;
        in++;
        const int score = left * 144 + hp[i];
        if (score > bestScore) { bestScore = score; best = i; }
    }
    const bool teams = selgame::TeamPlay();   // (Team Play: a wiped team loses)
    if (in < 1 || (in < 2 && (teams || hp[best] > 0))) return false;
    bool side[2] = {};
    for (int i = 0; i < 6; i++) if (hp[i] > 0 || selgame::ClashLivesLeft(i) > 0) side[i & 1] = true;
    const int stand = teams || (side[0] && side[1]) ? -1 : side[0] ? 1 : 0;   // the wiped side's first record
    static uint64_t logged = 0;
    if (stand >= 0 && (!logged || g_frame - logged > 3600)) { logged = g_frame; Log("clash: %d heroes left, all on hidden side %d: the round goes on", in, 1 - stand); }
    for (int i = 0; i < 6; i++) {
        const bool inGame = hp[i] > 0 || selgame::ClashLivesLeft(i) > 0;
        *reinterpret_cast<uint16_t*>(Rec(st, i) + game::kCharHealth) = i == best ? 1000 : inGame || i == stand ? 1 : 0;
    }
    reinterpret_cast<void (*)(uintptr_t)>(kJudge)(tbl);
    for (int i = 0; i < 6; i++) *reinterpret_cast<uint16_t*>(Rec(st, i) + game::kCharHealth) = hp[i];
    return true;
}
// Ratio (selgame "Ratio", 2026-12-29; as Capcom vs. SNK's ratios): in an uneven Tag Team or Team Play match the smaller team's health is worth
// more. The bar and the game's 144 stay as they are; damage to that team is divided instead, where the game takes it off,
// so a killing blow is judged right. Every way to lose health goes through two functions:
//   FUN_140639EE0(rec, damage) -> the damage a hit really does (2 calls: 0x140639E53 blocked hits / throws, 0x14063B0B0 hits)
//   FUN_14063CF60(rec, -damage) = scripted damage (2 calls: 0x14063CAAA, 0x14063CB42)
// The parts lost by dividing are carried over to the next hit, so many small hits add up right. At time over the judge
// compares health x ratio.
// Boss Clash uses the same calls: damage to the boss is divided by its Health setting (3 by default).
bool RatioNow() { return g_mode == Mode::Party && !Online() && !g_sessionVanilla && selgame::RatioMatch(); }
int g_ratioCarry[6] = {}, g_ratioLogged = 0;
int RatioScale(uintptr_t rec, int dmg) {
    const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
    int num, den;
    if (dmg <= 0 || !st) return dmg;
    const uintptr_t k = (rec - st - game::kCharRecBase) / game::kSideBlockStride;
    if (BossNow()) {
        if (k != selgame::kBossRec) {   // Boss Damage (nobody but the boss hurts a challenger)
            if (g_hurtNow || selgame::BossDamage() <= 100) return dmg;
            num = 100; den = selgame::BossDamage();
        } else { num = (g_armor ? 2 : 1) * selgame::BossHealth(); den = 100; }   // (behind the armor half of that: breaking it pays)
    } else if (!RatioNow() || !selgame::HealthRatio(Read<uint8_t>(rec + game::kCharSide) & 1, &num, &den)) return dmg;
    if (k >= 6) return dmg;
    const int all = dmg * den + g_ratioCarry[k];
    g_ratioCarry[k] = all % num;
    if (g_ratioLogged < 60) { g_ratioLogged++; Log("ratio: rec%d damage %d -> %d (health %d)", (int)k, dmg, all / num, Read<uint16_t>(rec + game::kCharHealth)); }
    return all / num;
}
constexpr uintptr_t kDmgAmount = 0x140639EE0, kDmgScripted = 0x14063CF60;
const uintptr_t kDmgBlocked[1] = {0x140639E53}, kDmgHit[1] = {0x14063B0B0}, kDmgScriptCalls[2] = {0x14063CAAA, 0x14063CB42};
uint32_t RatioHit(uintptr_t rec, uint32_t dmg) {
    const int d = reinterpret_cast<uint32_t (*)(uintptr_t, uint32_t)>(kDmgAmount)(rec, dmg) & 0xFFFF;
    return uint32_t(RatioScale(rec, int16_t(d)));
}
// This one has already taken the full damage off the red health: the part not done goes back (never under the health left).
uint32_t RatioBlocked(uintptr_t rec, uint32_t dmg) {
    const int d = int16_t(reinterpret_cast<uint32_t (*)(uintptr_t, uint32_t)>(kDmgAmount)(rec, dmg) & 0xFFFF);
    const int out = RatioScale(rec, d);
    if (out < d) {
        auto* red = reinterpret_cast<int16_t*>(rec + game::kCharRedHealth);
        const int left = Read<uint16_t>(rec + game::kCharHealth) - out;
        *red = int16_t((std::min)(144, (std::max)(*red + d - out, left)));
    }
    return uint32_t(out);
}
void RatioScripted(uintptr_t rec, uint32_t minus) {
    const int d = -int16_t(minus & 0xFFFF);
    reinterpret_cast<void (*)(uintptr_t, uint32_t)>(kDmgScripted)(rec, uint32_t(-RatioScale(rec, d)) & 0xFFFF);
}
bool JudgeRatio(uintptr_t tbl) {
    if (!RatioNow()) return false;
    const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
    if (!st) return false;
    uint16_t hp[6];
    for (int i = 0; i < 6; i++) {
        auto* h = reinterpret_cast<uint16_t*>(Rec(st, i) + game::kCharHealth);
        hp[i] = *h;
        *h = uint16_t(hp[i] * selgame::RatioSize((i & 1) ^ 1));   // health x the other team's size
    }
    reinterpret_cast<void (*)(uintptr_t)>(kJudge)(tbl);
    for (int i = 0; i < 6; i++) *reinterpret_cast<uint16_t*>(Rec(st, i) + game::kCharHealth) = hp[i];
    return true;
}
// Boss Clash: the hidden sides are 1P 3P 5P and 2P (the boss) 4P 6P, so the judge sees stand-ins for its call: record 0 for the five, the
// boss's own record for the boss. Down = 0; both still in = their share of the health they began with (what counts at time over).
bool JudgeBoss(uintptr_t tbl) {
    if (!g_ffa || !g_pointFix || !BossNow()) return false;
    const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
    if (!st) return false;
    uint16_t hp[6];
    int five = 0;
    for (int i = 0; i < 6; i++) { hp[i] = Read<uint16_t>(Rec(st, i) + game::kCharHealth); if (i != selgame::kBossRec) five += hp[i]; }
    const int boss = hp[selgame::kBossRec];
    for (int i = 0; i < 6; i++) *reinterpret_cast<uint16_t*>(Rec(st, i) + game::kCharHealth) = 0;
    if (five) *reinterpret_cast<uint16_t*>(Rec(st, 0) + game::kCharHealth) = uint16_t((std::max)(1, five * 10 / selgame::BossChallengers()));
    if (boss) *reinterpret_cast<uint16_t*>(Rec(st, selgame::kBossRec) + game::kCharHealth) = uint16_t(boss * 10);
    reinterpret_cast<void (*)(uintptr_t)>(kJudge)(tbl);
    for (int i = 0; i < 6; i++) *reinterpret_cast<uint16_t*>(Rec(st, i) + game::kCharHealth) = hp[i];
    static uint64_t logged = 0;
    if ((!five || !boss) && g_frame - logged > 600) { logged = g_frame; Log("boss: the round is over: boss %d, the five %d", boss, five); }
    return true;
}
void Judge(uintptr_t tbl) {
    using Fn = void (*)(uintptr_t);
    if (JudgeBoss(tbl)) return;
    if (JudgeRatio(tbl)) return;
    uintptr_t st = g_ffa && g_pointFix ? Read<uintptr_t>(game::kStatePtr) : 0;
    if (JudgeLives(st, tbl)) return;
    int fake = -1;
    if (st && !selgame::TeamPlay()) {   // (Team Play: a wiped team loses, as in a normal match)
        int alive = 0, sideSum[2] = {0, 0};
        for (int i = 0; i < 6; i++) {
            int hp = Read<uint16_t>(Rec(st, i) + game::kCharHealth);
            if (hp > 0) alive++;
            sideSum[i & 1] += hp;
        }
        for (int s = 0; s < 2 && alive >= 2 && fake < 0; s++)
            if (sideSum[s] == 0) fake = s;   // records s, s+2, s+4: all at 0, any of them will do
    }
    if (fake >= 0) *reinterpret_cast<uint16_t*>(Rec(st, fake) + game::kCharHealth) = 1;
    reinterpret_cast<Fn>(kJudge)(tbl);
    if (fake >= 0) *reinterpret_cast<uint16_t*>(Rec(st, fake) + game::kCharHealth) = 0;
}
// - Opponent rewrite: at the end of its fighter loop FUN_14061F030 sets every record's +0x2C0 back to the
//   other team's point (6 stores `MOV [RAX+disp32], RCX` at 0x14061F7F7 / F805 / F813 (+0x5D58 / 4EE8 /
//   4078 = T+0x38) and F828 / F836 / F844 (+0x6490 / 5620 / 47B0 = T+0x20)). The facing pass after it then
//   turned heroes towards that (often KO'd, parked) point and Retarget turned them back next frame - heroes
//   spun in place. In a Hero Clash fight the 6 stores are NOPs (7-byte 0F 1F 80 00000000), restored after.
const uintptr_t kOppStores[6] = {0x14061F7F7, 0x14061F805, 0x14061F813, 0x14061F828, 0x14061F836, 0x14061F844};
uint8_t g_oppOrig[6][7] = {};
bool g_oppNopped = false, g_oppChecked = false, g_oppOk = false;
void SetOppStores(bool nop) {
    if (!g_oppChecked) {
        g_oppChecked = true;
        g_oppOk = true;
        for (int i = 0; i < 6; i++) {
            auto* q = reinterpret_cast<const uint8_t*>(kOppStores[i]);
            if (q[0] != 0x48 || q[1] != 0x89 || q[2] != 0x88) g_oppOk = false;
            memcpy(g_oppOrig[i], q, 7);
        }
        if (!g_oppOk) Log("clash: opponent stores unexpected, not patched");
    }
    if (!g_oppOk || nop == g_oppNopped) return;
    static const uint8_t kNop7[7] = {0x0F, 0x1F, 0x80, 0, 0, 0, 0};
    for (int i = 0; i < 6; i++) {
        auto* q = reinterpret_cast<uint8_t*>(kOppStores[i]);
        DWORD old;
        VirtualProtect(q, 7, PAGE_EXECUTE_READWRITE, &old);
        memcpy(q, nop ? kNop7 : g_oppOrig[i], 7);
        VirtualProtect(q, 7, old, &old);
    }
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    g_oppNopped = nop;
}
bool CheckCalls(const uintptr_t* sites, int n, uintptr_t target, uint8_t op = 0xE8) {
    for (int i = 0; i < n; i++) {
        auto* p = reinterpret_cast<uint8_t*>(sites[i]);
        if (p[0] != op || sites[i] + 5 + *reinterpret_cast<int32_t*>(p + 1) != target) {
            Log("clash: call site %llX unexpected, not patched", (unsigned long long)sites[i]);
            return false;
        }
    }
    return true;
}
// Bodies keep apart: the game's pair routine FUN_140622B60 runs for the 9 pairs of one team's hero and the other's (calls at 0x140622E44 ..
// 0x140622F14), so in a clash 1P / 3P / 5P went through each other, and so did 2P / 4P / 6P: Rogue's hyper slid past its victim and the
// rest of her combo missed (TheSplitScreenGuy 2026-12-28). After the last pair a clash gets the 6 others. Team Play: teammates stay as they were.
constexpr uintptr_t kBodyPair = 0x140622B60;
const uintptr_t kBodyPairLast[1] = {0x140622F14};
void BodyPairLast(uintptr_t a, uintptr_t b) {
    using Fn = void (*)(uintptr_t, uintptr_t);
    const Fn pair = reinterpret_cast<Fn>(kBodyPair);
    pair(a, b);   // (records 4 and 5, one of the boss's five each side: they may push each other)
    const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
    if (!st || !g_ffa || !selgame::HeroClash() || selgame::TeamPlay()) return;
    if (selgame::BossClash()) { pair(Rec(st, 1), Rec(st, 3)); pair(Rec(st, 1), Rec(st, 5)); return; }   // the boss and the two on its hidden side
    for (int s = 0; s < 2; s++) { pair(Rec(st, s), Rec(st, s + 2)); pair(Rec(st, s), Rec(st, s + 4)); pair(Rec(st, s + 2), Rec(st, s + 4)); }
}
void RedirectCalls(const uintptr_t* sites, int n, uint8_t* stub, void* to) {
    uint8_t code[14] = {0xFF, 0x25, 0, 0, 0, 0};
    uintptr_t dst = reinterpret_cast<uintptr_t>(to);
    memcpy(code + 6, &dst, 8);
    memcpy(stub, code, 14);
    DWORD old;
    for (int i = 0; i < n; i++) {
        auto* p = reinterpret_cast<uint8_t*>(sites[i]);
        int32_t rel = static_cast<int32_t>(reinterpret_cast<intptr_t>(stub) - static_cast<intptr_t>(sites[i] + 5));
        VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old);
        memcpy(p + 1, &rel, 4);
        VirtualProtect(p, 5, old, &old);
    }
}
bool g_callsPatched = false;
float* g_clampHalf = nullptr;   // half width used by the fighter screen-edge checks (see PatchFighterCalls)
float g_arenaHalf = 0.f;        // Hero Clash: arena = x 0 -/+ this (fixed; the camera pans / zooms inside it)
// Hero Clash on a custom stage with "stageWidth" wider than its widest view (TheSplitScreenGuy 2026-12-09: "in the original you could
// move left and right of the stage"): the stage's half width. The camera then follows the fighters across it (like the
// arcade / MvC2), the arena (g_arenaHalf) is held around the camera instead of x 0, and the stage ends are walls.
float g_panHalf = 0.f;
float g_panC = 0.f;   // the panning stage's centre x (stage.json "stageCenter"; the camera + walls travel g_panC -/+ g_panHalf)
extern float g_camX;
float* g_halfView = nullptr;    // screen half width for move / projectile code (see PatchFighterCalls)
double* g_halfViewD = nullptr;  // the same as a double (DAT_14097F6B8 = 320.0 users)
float* g_panDiv = nullptr;      // sound pan divisor (see PatchFighterCalls)
// The per-record input copy redirect alone (HeroInput: Simultaneous cells' CPU sides), installed when a
// select split starts; PatchFighterCalls (Hero Clash) then leaves that call site as it is.
bool g_inputHooked = false;
bool InstallInputHook() {
    if (g_inputHooked) return true;
    if (!CheckCalls(kRecInputCall, 1, kRecInput, 0xE9)) return false;
    uint8_t* page = nullptr;
    for (uintptr_t a = 0x13FFE0000; a > 0x100000000 && !page; a -= 0x10000)
        page = static_cast<uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(a), 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!page) { Log("input hook: no stub page near the exe"); return false; }
    RedirectCalls(kRecInputCall, 1, page, reinterpret_cast<void*>(&HeroInput));
    g_inputHooked = true;
    Log("input hook: per-record input copy redirected (Simultaneous CPU sides)");
    return true;
}
// The camera-update redirect alone (CamUpdate -> CamLock), for a breaking floor's fall in a regular match (user
// 2026-12-16: "make ground breaks work in regular mode as well"); PatchFighterCalls then leaves that site as it is.
bool g_camHooked = false;
bool InstallCamHook() {
    if (g_camHooked) return true;
    if (!CheckCalls(kCamUpdateJmp, 1, kCamUpdate, 0xE9)) return false;
    uint8_t* page = nullptr;
    for (uintptr_t a = 0x13FFD0000; a > 0x100000000 && !page; a -= 0x10000)
        page = static_cast<uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(a), 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!page) { Log("camera hook: no stub page near the exe"); return false; }
    RedirectCalls(kCamUpdateJmp, 1, page, reinterpret_cast<void*>(&CamUpdate));
    g_camHooked = true;
    Log("camera hook: camera update redirected (a breaking floor's fall in a regular match)");
    return true;
}
void InstallJudge() {
    auto* slot = reinterpret_cast<uintptr_t*>(kJudgeSlot);
    if (*slot == reinterpret_cast<uintptr_t>(&Judge)) return;
    if (*slot != kJudge) { Log("clash: round judge slot unexpected (%llX), not replaced", (unsigned long long)*slot); return; }
    DWORD old;
    VirtualProtect(slot, 8, PAGE_READWRITE, &old);
    *slot = reinterpret_cast<uintptr_t>(&Judge);
    VirtualProtect(slot, 8, old, &old);
}
// Ratio: the four damage calls and the round judge (once, at the first launch with Ratio on).
void InstallRatio() {
    static bool tried = false;
    if (tried) return;
    tried = true;
    if (!CheckCalls(kDmgBlocked, 1, kDmgAmount) || !CheckCalls(kDmgHit, 1, kDmgAmount) || !CheckCalls(kDmgScriptCalls, 2, kDmgScripted)) {
        Log("ratio: damage calls unexpected, no health ratio");
        return;
    }
    uint8_t* page = nullptr;
    for (uintptr_t a = 0x13FFC0000; a > 0x100000000 && !page; a -= 0x10000)
        page = static_cast<uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(a), 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!page) { Log("ratio: no stub page near the exe"); return; }
    RedirectCalls(kDmgBlocked, 1, page, reinterpret_cast<void*>(&RatioBlocked));
    RedirectCalls(kDmgHit, 1, page + 16, reinterpret_cast<void*>(&RatioHit));
    RedirectCalls(kDmgScriptCalls, 2, page + 32, reinterpret_cast<void*>(&RatioScripted));
    InstallJudge();
    Log("ratio: damage calls and round judge hooked");
}
bool PatchFighterCalls() {
    if (g_callsPatched) return true;
    if (!CheckCalls(kFighterCalls, 5, kFighterFrame) || !CheckCalls(kRecallCalls, 2, kRecall) ||
        (!g_camHooked && !CheckCalls(kCamUpdateJmp, 1, kCamUpdate, 0xE9)) || !CheckCalls(kHitPassCalls, 2, kHitPass) ||
        (!g_inputHooked && !CheckCalls(kRecInputCall, 1, kRecInput, 0xE9))) return false;
    uint8_t* page = nullptr;
    for (uintptr_t a = 0x13FFF0000; a > 0x100000000 && !page; a -= 0x10000)
        page = static_cast<uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(a), 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!page) { Log("clash: no stub page near the exe"); return false; }
    RedirectCalls(kFighterCalls, 5, page, reinterpret_cast<void*>(&FighterFrame));
    RedirectCalls(kRecallCalls, 2, page + 16, reinterpret_cast<void*>(&Recall));
    if (!g_camHooked) { RedirectCalls(kCamUpdateJmp, 1, page + 32, reinterpret_cast<void*>(&CamUpdate)); g_camHooked = true; }
    RedirectCalls(kHitPassCalls, 2, page + 48, reinterpret_cast<void*>(&HitPass));
    if (!g_inputHooked) { RedirectCalls(kRecInputCall, 1, page + 64, reinterpret_cast<void*>(&HeroInput)); g_inputHooked = true; }
    if (CheckCalls(kHitApplyCall, 1, kHitApply)) RedirectCalls(kHitApplyCall, 1, page + 80, reinterpret_cast<void*>(&HitApply));
    else Log("clash: hit-apply call site 1406218EA unexpected, not hooked");
    {
        uintptr_t site[2] = {};
        int n = 0;
        for (const uintptr_t* f : {kThrowFns[0], kThrowFns[1]})
            for (uintptr_t a = f[0]; a + 5 <= f[0] + f[1]; a++)
                if (Read<uint8_t>(a) == 0xE8 && a + 5 + Read<int32_t>(a + 1) == kThrowBox) { if (n < 2) site[n] = a; n++; break; }
        if (n == 2) RedirectCalls(site, 2, page + 128, reinterpret_cast<void*>(&ThrowBox));
        else Log("clash: throw checks unexpected, the boss can be thrown");
    }
    if (CheckCalls(kFightStepCalls, 2, kFightStep)) RedirectCalls(kFightStepCalls, 2, page + 144, reinterpret_cast<void*>(&FightStep));
    else Log("clash: fight step calls unexpected, no Boss Size");
    if (CheckCalls(kTilesCalls, 1, kTiles) && CheckCalls(kTileDrawCalls, 2, kTileDraw)) {
        RedirectCalls(kTilesCalls, 1, page + 160, reinterpret_cast<void*>(&BeamTiles));
        RedirectCalls(kTileDrawCalls, 2, page + 176, reinterpret_cast<void*>(&BeamDraw));
    } else Log("clash: tile calls unexpected, Mega Man's giant beam flickers at boss size");
    if (CheckCalls(kBodyPairLast, 1, kBodyPair)) RedirectCalls(kBodyPairLast, 1, page + 112, reinterpret_cast<void*>(&BodyPairLast));
    else Log("clash: body pair call 140622F14 unexpected, 1P / 3P / 5P walk through each other");
    g_explodeOrig = reinterpret_cast<ExplodeFn>(EntryDetour(kExplode, kExplodePrologue, sizeof(kExplodePrologue), reinterpret_cast<void*>(&Explode)));
    if (!g_explodeOrig) Log("boss size: explosion function 1407491D0 unexpected, a big boss's explosions stay small");
    if (!InstallObjRun()) Log("clash: effect loop 14061E520 unexpected, effects keep the screen's heights");
    InstallSpider(); InstallGambit();
    if (!InstallCpuTagGuard()) Log("clash: CPU tag decision 14074C370 unexpected, not guarded");
    g_tagRequestOrig = reinterpret_cast<TagRequestFn>(EntryDetour(kTagRequest, kTagRequestPrologue, sizeof(kTagRequestPrologue),
                                                                  reinterpret_cast<void*>(&TagRequest)));
    if (!g_tagRequestOrig) Log("clash: tag request 14074C4C0 unexpected, not guarded");
    g_onScreenXOrig = reinterpret_cast<OnScreenFn>(EntryDetour(kOnScreenX, kOnScreenPrologue, sizeof(kOnScreenPrologue),
                                                               reinterpret_cast<void*>(&OnScreenX)));
    g_onScreenXYOrig = reinterpret_cast<OnScreenFn>(EntryDetour(kOnScreenXY, kOnScreenPrologue, sizeof(kOnScreenPrologue),
                                                                reinterpret_cast<void*>(&OnScreenXY)));
    if (!g_onScreenXOrig || !g_onScreenXYOrig) Log("clash: on-screen checks unexpected, not hooked");
    int edges = 0;
    for (const auto& fn : kEdgeCheckFns)
        for (uintptr_t a = fn[0]; a + 5 <= fn[0] + fn[1]; a++) {
            const uintptr_t site[1] = {a};
            if (Read<uint8_t>(a) != 0xE8 || a + 5 + Read<int32_t>(a + 1) != kWorldToScreen) continue;
            RedirectCalls(site, 1, page + 96, reinterpret_cast<void*>(&WorldToZoomedScreen));
            edges++;
            break;
        }
    Log("clash: %d of 4 screen top / bottom checks follow the zoom", edges);
    {
        auto* slot = reinterpret_cast<uintptr_t*>(kPartnersJoinSlot);
        if (*slot == kPartnersJoin) {
            DWORD old;
            VirtualProtect(slot, 8, PAGE_READWRITE, &old);
            *slot = reinterpret_cast<uintptr_t>(&PartnersJoin);
            VirtualProtect(slot, 8, old, &old);
        } else {
            Log("clash: partner join-in slot unexpected (%llX), not replaced", (unsigned long long)*slot);
        }
    }
    g_setActionOrig = reinterpret_cast<SetActionFn>(EntryDetour(kSetAction, kSetActionPrologue, sizeof(kSetActionPrologue),
                                                                reinterpret_cast<void*>(&SetAction)));
    if (!g_setActionOrig) Log("clash: set-action 140635AD0 unexpected, leave-screen not blocked");
    InstallJudge();
    // The fighter screen-edge checks (FUN_140624440 / 1406246E0 / 1406247F0) read the half-screen-width
    // constant DAT_14097D594 (320) directly: their 3 `MOVSS xmm, [rip+disp32]` loads are repointed at a
    // float of our own (page + 0x100): 320 normally, the stage half width in Hero Clash (whole stage usable).
    // (Patching the constant itself also changes the projection and the HUD layout.)
    // Sound pan: the character / shared sound senders (FUN_140609990, FUN_1406095F0) pan by (screen x - 320)
    // / 5 (DAT_1408E2A60), clamped to -64..63 - at 3x zoom heroes near the sides were panned fully into one
    // speaker ("sounds missing on the right"). Their `DIVSS xmm0, [rip+disp32]` loads use a float of ours:
    // 5 normally, 5 x zoom in Hero Clash.
    g_panDiv = reinterpret_cast<float*>(page + 0x104);
    *g_panDiv = 5.f;
    for (uintptr_t a : {0x1406099C1ull, 0x140609636ull}) {
        auto* q = reinterpret_cast<uint8_t*>(a);
        if (q[0] != 0xF3 || q[1] != 0x0F || q[2] != 0x5E || (q[3] & 0xC7) != 0x05 ||
            a + 8 + *reinterpret_cast<int32_t*>(q + 4) != 0x1408E2A60) {
            Log("clash: pan load %llX unexpected, not patched", (unsigned long long)a);
            continue;
        }
        int32_t disp = static_cast<int32_t>(reinterpret_cast<intptr_t>(g_panDiv) - static_cast<intptr_t>(a + 8));
        DWORD old;
        VirtualProtect(q, 8, PAGE_EXECUTE_READWRITE, &old);
        memcpy(q + 4, &disp, 4);
        VirtualProtect(q, 8, old, &old);
    }
    // Screen geometry in move / projectile code (TheSplitScreenGuy 2026-11-22: Morrigan's and Iron Man's beam supers cut off
    // when fired outward near a side; test: Cable's Hyper Viper Beam fired outward from x -840 showed no beam,
    // its end being camera x - 320): these routines compute the screen edges as camera x -/+ the half width
    // DAT_14097D594 (320), or the centre as edge +/- it. Their SSE loads of it ([F3/66] 0F op ModRM(rip)
    // disp32, operand 0x14097D594) read g_halfView instead: 320 x zoom in Hero Clash (CamLock), 320 otherwise;
    // CamLock also puts the camera edges S+0x6990 / 6994 at camera x -/+ 320 x zoom then.
    g_halfView = reinterpret_cast<float*>(page + 0x108);
    *g_halfView = 320.f;
    {
        static const struct { uintptr_t at; uint32_t size; } kGeo[] = {
            {0x1406586C0, 648}, {0x140658DA0, 943}, {0x140659BA0, 844}, {0x14065A460, 83},  {0x14065A8C0, 122},
            {0x14065C0A0, 426}, {0x1406A7F60, 55},  {0x1406A7FF0, 256}, {0x1406A8250, 176}, {0x1406AA1C0, 233},
            {0x1406AA2B0, 66},  {0x1406BB910, 486}, {0x1406EB8E0, 917}, {0x140711130, 718}, {0x140711D50, 126},
            {0x14077D060, 190}, {0x14077D330, 500}, {0x14077D530, 922}, {0x14077DBE0, 655}, {0x14077E630, 604}};
        int patched = 0;
        for (const auto& fn : kGeo)
            for (uint32_t i = 2; i + 5 <= fn.size; i++) {
                auto* q = reinterpret_cast<uint8_t*>(fn.at + i);
                if (q[-2] != 0x0F || (q[0] & 0xC7) != 0x05) continue;   // 0F op ModRM(mod 00, rm 101) disp32
                uint8_t op = q[-1];
                if (op != 0x10 && op != 0x58 && op != 0x5C && op != 0x59 && op != 0x2F && op != 0x2E && op != 0x5D && op != 0x5F)
                    continue;   // movss / addss / subss / mulss / comiss / ucomiss / minss / maxss
                uintptr_t next = fn.at + i + 5;
                if (next + *reinterpret_cast<int32_t*>(q + 1) != 0x14097D594) continue;
                int32_t disp = static_cast<int32_t>(reinterpret_cast<intptr_t>(g_halfView) - static_cast<intptr_t>(next));
                DWORD old;
                VirtualProtect(q + 1, 4, PAGE_EXECUTE_READWRITE, &old);
                memcpy(q + 1, &disp, 4);
                VirtualProtect(q + 1, 4, old, &old);
                patched++;
            }
        // The same with the double 320.0 at 0x14097F6B8 (camera x -/+ it: off-screen checks; TheSplitScreenGuy: Jill's
        // zombies despawned soon after appearing at the zoomed edge, Iron Man's beam toward the centre cut
        // short). Ghidra's function sizes for switch cases are short, so each range gets 0x80 extra bytes.
        g_halfViewD = reinterpret_cast<double*>(page + 0x110);
        *g_halfViewD = 320.0;
        static const struct { uintptr_t at; uint32_t size; } kGeoD[] = {
            {0x140678960, 63},  {0x140678BE0, 141}, {0x1406793E0, 417}, {0x14067AE50, 346}, {0x14067BAA0, 290},
            {0x14067CAA0, 258}, {0x14067D120, 162}, {0x14067D3A0, 191}, {0x1406C2DF0, 15},  {0x1406C2FD0, 291},
            {0x1406C3280, 243}, {0x1406F50C0, 219}, {0x1406FF8B0, 225}, {0x14077CE00, 506}, {0x14077D060, 190},
            {0x14077D330, 500}, {0x14077D530, 922}, {0x14077DBE0, 655}, {0x14077E630, 604}};
        int patchedD = 0;
        for (const auto& fn : kGeoD)
            for (uint32_t i = 2; i + 5 <= fn.size + 0x80; i++) {
                auto* q = reinterpret_cast<uint8_t*>(fn.at + i);
                if (q[-2] != 0x0F || (q[0] & 0xC7) != 0x05) continue;
                uint8_t op = q[-1];
                if (op != 0x10 && op != 0x58 && op != 0x5C && op != 0x59 && op != 0x2F && op != 0x2E && op != 0x5D && op != 0x5F)
                    continue;
                uintptr_t next = fn.at + i + 5;
                if (next + *reinterpret_cast<int32_t*>(q + 1) != 0x14097F6B8) continue;
                int32_t disp = static_cast<int32_t>(reinterpret_cast<intptr_t>(g_halfViewD) - static_cast<intptr_t>(next));
                DWORD old;
                VirtualProtect(q + 1, 4, PAGE_EXECUTE_READWRITE, &old);
                memcpy(q + 1, &disp, 4);
                VirtualProtect(q + 1, 4, old, &old);
                patchedD++;
                Log("clash: half-width double load at %llX redirected", (unsigned long long)(fn.at + i - 3));
            }
        Log("clash: %d screen half-width loads in move code redirected (+%d double)", patched, patchedD);
    }
    g_clampHalf = reinterpret_cast<float*>(page + 0x100);
    *g_clampHalf = 320.f;
    for (uintptr_t a : {0x140624477ull, 0x14062478Bull, 0x1406248A8ull}) {
        auto* q = reinterpret_cast<uint8_t*>(a);
        if (q[0] != 0xF3 || q[1] != 0x0F || q[2] != 0x10 || (q[3] & 0xC7) != 0x05 ||
            a + 8 + *reinterpret_cast<int32_t*>(q + 4) != 0x14097D594) {
            Log("clash: edge load %llX unexpected, not patched", (unsigned long long)a);
            continue;
        }
        int32_t disp = static_cast<int32_t>(reinterpret_cast<intptr_t>(g_clampHalf) - static_cast<intptr_t>(a + 8));
        DWORD old;
        VirtualProtect(q, 8, PAGE_EXECUTE_READWRITE, &old);
        memcpy(q + 4, &disp, 4);
        VirtualProtect(q, 8, old, &old);
    }
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    g_callsPatched = true;
    Log("clash: fighter-update + recall + camera calls patched (stubs at %llX)", (unsigned long long)reinterpret_cast<uintptr_t>(page));
    return true;
}
bool Fighting();
// The round is being fought (team phase S+0x324E0 == 4). Unlike Fighting() this stays true after the first
// heroes (records 0 / 1) are KO'd - FixStates / Retarget must keep running then.
bool FightPhase() {
    if (!InMatch()) return false;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        return st && Read<uint8_t>(st + 0x324E0) == 4;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// A spawned hero can be left in state +0x04/+0x05 = 0/0 (seen: B.B. Hood, every match) - it moves and
// attacks but can't be hit there. In a Hero Clash fight, on-screen living heroes in 0/0 go back to 1/0.
void FixStates() {
    if (!g_pointFix || !FightPhase()) return;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        for (int i = 0; i < 6 && st; i++) {
            auto* b = reinterpret_cast<uint8_t*>(Rec(st, i));
            if (b[0] && b[4] == 0 && b[5] == 0 && Read<uint16_t>(Rec(st, i) + game::kCharHealth) > 0) {
                b[4] = 1;
                static int logged = 0;
                if (logged++ < 10) Log("clash: rec%d (ch %02X) state 0/0 -> 1/0", i, b[1]);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Player facing (TheSplitScreenGuy 2026-11-22): heroes driven by a player don't turn on their own - the player flicks
// the right stick left / right to face that way (kept until the next flick), so they can block attacks from
// either side (MvC2 blocks by holding away from the opponent; both the turning and the "back" direction are
// worked out from the target +0x2C0). The target becomes the nearest living hero on the chosen side; with
// nobody there, a copy of the nearest hero's record placed 300 units out on that side (g_faceDummy) - the
// game only reads it for facing / guard / AI. Bots (no player connected) keep the automatic targets.
int g_face[6] = {};                 // -1 left, 1 right, 0 = not set yet (taken from the hero at first use)
int g_faceStick[6] = {};            // last right-stick value (flick = edge from 0)
int g_faceForce[6] = {};            // debug "face <player> <l|r>": a simulated flick
alignas(16) uint8_t g_faceDummy[6][0x738];
// Setting (editor Game settings, selgame::ClashFacing): right stick only / automatic (as bots) / both =
// automatic, and a flick turns the hero that way for kFaceHold frames before the automatic facing returns.
uint64_t g_faceUntil[6] = {};
// A player's motion in progress (TheSplitScreenGuy 2026-12-28: "some of the inputs might be affected by the auto turning"): the frame of
// the last change of the held directions. Any direction counts, not only Down (half circles and Dragon Punches start with
// another one); a direction just held doesn't, so a crouching blocker still turns to a nearer hero. Raging Demon style
// inputs start with buttons: for the heroes who have one, a button press counts too.
uint64_t g_motionAt[6] = {};
constexpr uint64_t kMotionHold = 15;
bool InMotion(int i) { return g_motionAt[i] && g_frame - g_motionAt[i] < kMotionHold; }
void WatchMotion(int i, uint8_t ch) {
    static uint32_t was[6] = {};
    if (!input::Connected(i)) { was[i] = 0; g_motionAt[i] = 0; return; }
    const uint32_t w = input::Word(i), dirs = game::kUp | game::kDown | game::kLeft | game::kRight, now = w & dirs;
    const bool demon = ch == 0x04 || ch == 0x12 || ch == 0x1E || ch == 0x22 || ch == 0x23;   // Anakaris, Hayato, Akuma, Sakura, Dan
    if ((now && now != (was[i] & dirs)) || (demon && (w & ~was[i] & ~dirs))) g_motionAt[i] = g_frame;
    if (onebtn::Playing(i, g_frame)) g_motionAt[i] = g_frame;   // (a one-button move is a motion as well)
    was[i] = w;
}
constexpr uint64_t kFaceHold = 90;   // 1.5 s
bool HumanFacing(uintptr_t st, int i, const bool* alive, const float* x) {
    if (!input::Connected(i)) return false;
    int mode = selgame::ClashFacing();
    if (mode == selgame::kFaceAuto) return false;
    uintptr_t r = Rec(st, i);
    auto* b = reinterpret_cast<uint8_t*>(r);
    int sx = input::RightStickX(i);
    bool flick = sx && sx != g_faceStick[i];
    g_faceStick[i] = sx;
    if (g_faceForce[i]) { sx = g_faceForce[i]; flick = true; g_faceForce[i] = 0; }
    if (mode == selgame::kFaceBoth) {
        if (flick) { g_face[i] = sx; g_faceUntil[i] = g_frame + kFaceHold; }
        if (g_frame >= g_faceUntil[i]) return false;   // automatic again
        if (InMotion(i)) g_faceUntil[i] = (std::max)(g_faceUntil[i], g_frame + 2);   // (not in the middle of a motion)
    } else {
        if (!g_face[i]) g_face[i] = b[0x282] ? 1 : -1;   // +0x282 set = facing right (sprites are stored facing left)
        if (flick) g_face[i] = sx;
    }
    int best = -1, any = -1;
    float bestD = 1e30f, anyD = 1e30f;
    for (int j = 0; j < 6; j++) {
        if (selgame::SameSide(i, j) || !alive[j]) continue;   // (a teammate is no target: they could be thrown)
        float dx = x[j] - x[i], d = dx < 0 ? -dx : dx;
        if (d < anyD) { anyD = d; any = j; }
        if (dx * g_face[i] > 0 && d < bestD) { bestD = d; best = j; }
    }
    uintptr_t tgt;
    if (best >= 0) {
        tgt = Rec(st, best);
    } else if (any >= 0) {
        memcpy(g_faceDummy[i], reinterpret_cast<void*>(Rec(st, any)), 0x738);
        *reinterpret_cast<float*>(g_faceDummy[i] + 0x50) = x[i] + g_face[i] * 300.f;
        g_faceDummy[i][0x310] = 0;   // never a super-freeze source
        tgt = reinterpret_cast<uintptr_t>(g_faceDummy[i]);
    } else {
        return false;
    }
    *reinterpret_cast<uintptr_t*>(r + 0x2C0) = tgt;
    return true;
}
// Targets (free-for-all): every hero's opponent pointer +0x2C0 (facing, AI, homing / command-grab moves,
// auto-guard distance) = the nearest other living hero on screen, either team. The game rewrites +0x2C0
// at the end of its fighter loop (other team's point), and the fighters run before that, so the value
// written here (before and after each step) is what they use. With nobody else alive it stays as it is.
void Retarget() {
    if (!g_ffa || !g_pointFix || !FightPhase()) return;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        bool alive[6];
        float x[6], y[6];
        for (int i = 0; i < 6; i++) {
            uintptr_t r = Rec(st, i);
            alive[i] = Read<uint8_t>(r) && Read<uint16_t>(r + game::kCharHealth) > 0;
            x[i] = Read<float>(r + 0x50);
            y[i] = Read<float>(r + 0x54);
        }
        // Super-freeze flag +0x310: a hero whose target has it set skips its whole update (FUN_14063E4A0's
        // first check - the normal hyper flash). The game clears it only for the teams' points (FUN_1406283A0),
        // so on the other heroes it could stay set and freeze everyone targeting them (seen: Doom +0x310 = 2
        // for a minute, Cable and Cap frozen; the earlier "slowdowns" too). Flags older than 2 s are cleared,
        // and flagged heroes are not picked as targets.
        static uint64_t flagSince[6] = {};
        bool frozenTgt[6];
        for (int i = 0; i < 6; i++) {
            auto* f = reinterpret_cast<uint8_t*>(Rec(st, i) + 0x310);
            if (!*f) { flagSince[i] = 0; frozenTgt[i] = false; continue; }
            if (!flagSince[i]) flagSince[i] = g_frame;
            if (g_frame - flagSince[i] > 120) {
                Log("clash: rec%d super-freeze flag %d stuck for 2 s -> cleared", i, *f);
                *f = 0;
                flagSince[i] = 0;
            }
            frozenTgt[i] = *f != 0;
        }
        // Target hold (TheSplitScreenGuy 2026-11-22: bots kept turning around): a hero keeps its target for at least 60
        // frames (1 s) unless the target is down; after that it switches only to a clearly nearer hero
        // (distance below 70% of the current one's).
        static int cur[6] = {-1, -1, -1, -1, -1, -1};
        static uint64_t since[6] = {};
        auto dist = [&](int i, int j) {
            float dx = x[j] - x[i], dy = y[j] - y[i];
            return dx * dx + dy * dy * 0.25f;   // horizontal distance counts more
        };
        for (int i = 0; i < 6; i++) {
            if (!alive[i]) { cur[i] = -1; continue; }
            int best = -1;
            float bestD = 1e30f;
            for (int pass = 0; pass < 2 && best < 0; pass++)   // pass 0 skips heroes in a super freeze
                for (int j = 0; j < 6; j++) {
                    if (j == i || !alive[j] || (pass == 0 && frozenTgt[j])) continue;
                    if (selgame::SameSide(i, j)) continue;   // Team Play, Boss Clash: the other side only
                    float dd = dist(i, j);
                    if (dd < bestD) { bestD = dd; best = j; }
                }
            int c = cur[i];
            // A player in the middle of a motion keeps their target (and so their facing): a turn half-way made it
            // backwards (TheSplitScreenGuy 2026-11-22: Jin's QCF + K+K hyper hard to do; test: 16 turns in 30 s in Hero Clash,
            // 0-5 in 1 vs 1). See InMotion.
            WatchMotion(i, Read<uint8_t>(Rec(st, i) + 1));
            const bool motion = InMotion(i);
            // A hero keeps the one it is hitting / grabbing as its target while that hero is still in the hit or
            // thrown state from it (victim +0x250 = attacking fighter, set by the hit registration FUN_140621C90;
            // attacker +0x240 = victim). Grab supers play on the target (+0x2C0): with the nearest hero there
            // instead, Rogue's grab super was cancelled on anyone but P1 / P2 (TheSplitScreenGuy 2026-11-22).
            {
                uintptr_t me = Rec(st, i), vic = Read<uintptr_t>(me + 0x240);
                int v = -1;
                for (int j = 0; j < 6; j++) if (j != i && Rec(st, j) == vic) v = j;
                // (not for a hero standing free in the middle of a motion: a shot of theirs that hits somebody behind them)
                const bool busy = motion && Read<uint8_t>(me + 0x280) == 0 && c >= 0 && c != i && c != v && alive[c];
                if (v >= 0 && !busy && alive[v] && Read<uintptr_t>(vic + 0x250) == me) {
                    uint8_t vs = Read<uint8_t>(vic + 5);
                    if (vs == 2 || vs == 3) {
                        cur[i] = v; since[i] = g_frame;
                        *reinterpret_cast<uintptr_t*>(me + 0x2C0) = vic;
                        continue;
                    }
                }
            }
            bool keep = c >= 0 && c != i && alive[c] && !frozenTgt[c] &&
                        (motion || g_frame - since[i] < 60 || best < 0 || bestD > dist(i, c) * 0.49f);   // 0.7^2
            if (!keep && best >= 0 && best != c) { cur[i] = best; since[i] = g_frame; }
            if (HumanFacing(st, i, alive, x)) continue;   // players choose their facing (right stick)
            if (cur[i] >= 0) *reinterpret_cast<uintptr_t*>(Rec(st, i) + 0x2C0) = Rec(st, cur[i]);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Safety net after the round's last KO (team phase 5 / 6, where Retarget no longer runs): a super-freeze flag
// still set after 3 s is cleared, so nobody stays frozen in the KO / win pose.
void EndFreezeSafety() {
    static uint64_t since[6] = {};
    __try {
        uintptr_t st = (g_ffa && g_pointFix && InMatch()) ? Read<uintptr_t>(game::kStatePtr) : 0;
        int ph = st ? Read<uint8_t>(st + 0x324E0) : 0;
        if (ph != 5 && ph != 6) { for (auto& t : since) t = 0; return; }
        for (int i = 0; i < 6; i++) {
            auto* f = reinterpret_cast<uint8_t*>(Rec(st, i) + 0x310);
            if (!*f) { since[i] = 0; continue; }
            if (!since[i]) since[i] = g_frame;
            if (g_frame - since[i] > 180) { Log("clash: rec%d super-freeze flag %d stuck after the KO -> cleared", i, *f); *f = 0; since[i] = 0; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// KO'd heroes leave the field 2 s (120 frames) after going down (TheSplitScreenGuy 2026-11-22: lying bodies blocked
// the living heroes): the game's own "partner leaves the screen" routine FUN_140624BE0(rec) (+0x00 = 0,
// +0x170 = 0, state reset, parked past the stage wall). Health stays 0, so the round end still sees them.
void ClearKoed() {
    static uint64_t downSince[6] = {};
    if (!g_ffa || !g_pointFix || !FightPhase()) { for (auto& t : downSince) t = 0; return; }
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        for (int i = 0; i < 6 && st; i++) {
            uintptr_t r = Rec(st, i);
            bool down = Read<uint8_t>(r) && Read<uint16_t>(r + game::kCharHealth) == 0;
            if (!down) { downSince[i] = 0; continue; }
            if (!downSince[i]) { downSince[i] = g_frame; continue; }
            if (g_frame - downSince[i] < 120) continue;
            reinterpret_cast<void (*)(uintptr_t)>(0x140624BE0)(r);
            downSince[i] = 0;
            Log("clash: rec%d (ch %02X) KO'd 2 s ago -> off the field", i, Read<uint8_t>(r + 1));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Abyss teams, boss-style chain (TheSplitScreenGuy 2026-12-14; Party Edition Versus / Training only, a side where a player picked
// an Abyss form - vsel::BossPicked; never the arcade boss, never Hero Clash, which has its own K.O. flow).
// Seen in a 3 vs 3: the game loads the Abyss forms behind the point with 0 health (no HUD bar, can't be tagged),
// and when an Abyss point is K.O.'d nobody comes in - it lies there until time over (its boss death runs the
// arcade's own form change, not the team hand-over). So for such a side:
//   - before the fight: its Abyss forms get full health (they count as alive, show on the HUD);
//   - during the match: the side's assist buttons are masked (A1 / A2: no tags, assists, team hypers);
//   - an Abyss point down for 2 s: off the field (FUN_140624BE0, as Hero Clash's ClearKoed), the next teammate with
//     health becomes the point (team-table slot 0 + orders swapped) and enters mid-fight like Respawn.
bool ChainSide(int side) { return !g_ffa && g_mode == Mode::Party && !Online() && vsel::BossPicked(side); }
// Abyss tags ("Abyss Teams: Tag Team", 2026-12-14): nothing extra needed - once the waiting forms have health (AbyssChain)
// and A1 / A2 aren't masked, the game's own tag works for them (seen: Abyss 1 <-> Abyss 2 on each tag press).
void AbyssMask(uint32_t* cur) {
    if (!InMatch() || selgame::AbyssTagTeam()) return;   // Versus Settings "Abyss Teams: Tag Team": tags / assists on
    for (int s = 0; s < 2; s++) if (ChainSide(s)) cur[s] &= ~(game::kA1 | game::kA2);
}
// TEMP diagnostic ([debug] hwwatch=1, 2026-12-14): which game code reads the char / chosen-char bytes of records 2
// and 3 during the fight. Hardware breakpoints never fire in this game (Dr7 stays set, no traps), so: guard pages
// on those records' pages for 3 s; each access traps once, is logged when it touches a watched byte, and the page is
// re-guarded after one single step. No code bytes touched.
namespace hww {
uintptr_t g_addr[4];
uintptr_t g_page[4];
DWORD g_prot[4];
int g_pages = 0;
volatile LONG g_armed = 0;
volatile LONG g_n = 0;
uintptr_t g_rip[512];
volatile LONG g_cnt[512];
uint8_t g_which[512];
volatile LONG g_ss = 0, g_gv = 0;
volatile DWORD g_mainTid = 0;   // the game-step thread (set from AbyssChain)
thread_local uintptr_t t_rearm = 0;
LONG CALLBACK Veh(EXCEPTION_POINTERS* e) {
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code == STATUS_GUARD_PAGE_VIOLATION && g_armed) {
        const uintptr_t a = e->ExceptionRecord->ExceptionInformation[1], pg = a & ~static_cast<uintptr_t>(0xFFF);
        int mine = -1;
        for (int i = 0; i < g_pages; i++) if (g_page[i] == pg) mine = i;
        if (mine < 0) return EXCEPTION_CONTINUE_SEARCH;
        InterlockedIncrement(&g_gv);
        for (int w = 0; w < 4; w++) {
            if (!(a <= g_addr[w] && g_addr[w] < a + 4)) continue;
            const uintptr_t rip = reinterpret_cast<uintptr_t>(e->ExceptionRecord->ExceptionAddress);
            const LONG n = g_n < 512 ? g_n : 512;
            LONG i = 0;
            for (; i < n; i++) if (g_rip[i] == rip && g_which[i] == w) { InterlockedIncrement(&g_cnt[i]); break; }
            if (i == n) { LONG k = InterlockedIncrement(&g_n) - 1; if (k < 512) { g_rip[k] = rip; g_which[k] = static_cast<uint8_t>(w); g_cnt[k] = 1; } }
        }
        t_rearm = pg;
        e->ContextRecord->EFlags |= 0x100;   // trap after this instruction, then guard the page again
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (code == EXCEPTION_SINGLE_STEP && t_rearm) {
        InterlockedIncrement(&g_ss);
        const uintptr_t pg = t_rearm;
        t_rearm = 0;
        if (g_armed) for (int i = 0; i < g_pages; i++) if (g_page[i] == pg) { DWORD o; VirtualProtect(reinterpret_cast<void*>(pg), 0x1000, g_prot[i] | PAGE_GUARD, &o); }
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
DWORD WINAPI Run(LPVOID) {
    AddVectoredExceptionHandler(1, Veh);
    const int mode = GetPrivateProfileIntW(L"debug", L"hwwatch", 0, input::IniPath().c_str());   // 1 round load, 2 fight health
    if (mode == 2) {
        for (;;) { Sleep(200); uintptr_t s2 = 0; __try { s2 = Read<uintptr_t>(game::kStatePtr); if (s2 && Read<uint8_t>(s2 + 0x324E0) == 4) break; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
        Sleep(3000);
    }
    // round load: after the VERSUS screen all six records are cleared (char 0, phase 0) until the fighters load
    bool sawPicks = mode == 2;
    for (; mode != 2;) {
        Sleep(1);
        uintptr_t st = 0;
        bool go = false;
        __try {
            st = Read<uintptr_t>(game::kStatePtr);
            if (st && Read<uint8_t>(st + 0x324E0) == 0) {
                int z = 0;
                for (int r = 0; r < 6; r++) z += Read<uint8_t>(Rec(st, r) + 1) == 0;
                if (Read<uint8_t>(Rec(st, 2) + 0x6C0) == 0x19) sawPicks = true;
                go = sawPicks && (z == 6 || mode == 2);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (go) break;
    }
    uintptr_t st = Read<uintptr_t>(game::kStatePtr);
    if (mode == 2) { g_addr[0] = Rec(st, 2) + 0x578; g_addr[1] = Rec(st, 3) + 0x578; g_addr[2] = Rec(st, 2) + 0x57C; g_addr[3] = Rec(st, 3) + 0x57C; }
    else { g_addr[0] = Rec(st, 2) + 1; g_addr[1] = Rec(st, 3) + 1; g_addr[2] = Rec(st, 2) + 0x6C0; g_addr[3] = Rec(st, 3) + 0x6C0; }
    Log("hww: watching rec2 ch %02X / rec3 ch %02X", Read<uint8_t>(g_addr[0]), Read<uint8_t>(g_addr[1]));
    for (int w = 0; w < 4; w++) {
        const uintptr_t pg = g_addr[w] & ~static_cast<uintptr_t>(0xFFF);
        bool have = false;
        for (int i = 0; i < g_pages; i++) have |= g_page[i] == pg;
        if (have) continue;
        MEMORY_BASIC_INFORMATION mi{};
        VirtualQuery(reinterpret_cast<void*>(pg), &mi, sizeof mi);
        g_page[g_pages] = pg; g_prot[g_pages] = mi.Protect; g_pages++;
    }
    InterlockedExchange(&g_armed, 1);
    for (int i = 0; i < g_pages; i++) { DWORD o; VirtualProtect(reinterpret_cast<void*>(g_page[i]), 0x1000, g_prot[i] | PAGE_GUARD, &o); }
    Log("hww: %d pages guarded", g_pages);
    for (int k = 0; k < 30000 && Read<uint8_t>(st + 0x324E0) != 4; k++) Sleep(1);
    Sleep(mode == 2 ? 3000 : 2000);
    InterlockedExchange(&g_armed, 0);
    for (int i = 0; i < g_pages; i++) { DWORD o; VirtualProtect(reinterpret_cast<void*>(g_page[i]), 0x1000, g_prot[i], &o); }
    Sleep(100);
    Log("hww: unguarded; page traps %ld, single-steps %ld, watched hits %ld", g_gv, g_ss, g_n);
    const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const LONG n = g_n < 512 ? g_n : 512;
    for (LONG i = 0; i < n; i++)
        Log("hww: %s rip %p (img+%llX) x%ld", g_which[i] == 0 ? "rec2 ch " : g_which[i] == 1 ? "rec3 ch " : g_which[i] == 2 ? "rec2 cho" : "rec3 cho",
            reinterpret_cast<void*>(g_rip[i]), static_cast<unsigned long long>(g_rip[i] - base), g_cnt[i]);
    return 0;
}void Start() {
    static bool started = false;
    if (started) return;
    started = true;
    if (input::IniPath().empty() || GetPrivateProfileIntW(L"debug", L"hwwatch", 0, input::IniPath().c_str()) == 0) return;
    CloseHandle(CreateThread(nullptr, 0, Run, nullptr, 0, nullptr));
}
}  // namespace hww
void AbyssChain() {
    hww::Start();
    hww::g_mainTid = GetCurrentThreadId();
    static uint64_t downSince[2] = {};
    if (!InMatch() || (!ChainSide(0) && !ChainSide(1))) { downSince[0] = downSince[1] = 0; return; }
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr), tt = Read<uintptr_t>(game::kTeamTablePtr);
        if (!st || !tt) return;
        const uint8_t ph = Read<uint8_t>(st + 0x324E0);
        for (int s = 0; s < 2; s++) {
            if (!ChainSide(s)) continue;
            auto* slot = reinterpret_cast<uintptr_t*>(tt + 0x20 + s * 0x18);
            // Partner HUD bars (2026-12-14): a bar's per-frame routine (0x1406516E0) skips records with a boss-form
            // flag (+0x56C & 0x7000000), so it's kept off the waiting Abyss forms (off the field, not the point);
            // the game sets it again when a form comes in. Bar creation: PartnerBar (outside clash).
            for (int k = 0; k < vsel::TeamSize(s); k++) {
                uintptr_t r = Rec(st, s + k * 2);
                if (r == slot[0] || Read<uint8_t>(r) || !vsel::IsBoss(Read<uint8_t>(r + 1))) continue;
                auto* fl = reinterpret_cast<uint32_t*>(r + 0x56C);
                if (*fl & 0x7000000u) *fl &= ~0x7000000u;
            }
            if (ph < 4) {   // before the fight: the waiting Abyss forms alive
                for (int k = 0; k < vsel::TeamSize(s); k++) {
                    uintptr_t r = Rec(st, s + k * 2);
                    if (!vsel::IsBoss(Read<uint8_t>(r + 1)) || Read<uint16_t>(r + game::kCharHealth)) continue;
                    *reinterpret_cast<uint16_t*>(r + game::kCharHealth) = 144;
                    *reinterpret_cast<uint16_t*>(r + game::kCharRedHealth) = 144;
                    static int logged = 0;
                    if (logged++ < 12) Log("abyss: side %d rec%d (ch %02X) waiting with full health (boss chain)", s + 1, s + k * 2, Read<uint8_t>(r + 1));
                }
                downSince[s] = 0;
                continue;
            }
            if (ph != 4) continue;
            uintptr_t pt = slot[0];
            if (!pt || Read<uint16_t>(pt + game::kCharHealth)) { downSince[s] = 0; continue; }
            int next = -1;
            for (int k = 1; k < 3 && next < 0; k++)
                if (slot[k] && Read<uint16_t>(slot[k] + game::kCharHealth)) next = k;
            if (next < 0) { downSince[s] = 0; continue; }   // the last one: the game's own round end
            // A K.O.'d Abyss point, or (mixed team, seen 2026-12-14: Anakaris K.O.'d, Abyss 3 never came in) a
            // regular point whose next teammate is an Abyss form - the game's own hand-over skips those.
            // A regular point followed by a regular teammate is left to the game.
            if (!vsel::IsBoss(Read<uint8_t>(pt + 1)) && !vsel::IsBoss(Read<uint8_t>(slot[next] + 1))) { downSince[s] = 0; continue; }
            if (!downSince[s]) { downSince[s] = g_frame; continue; }
            if (g_frame - downSince[s] < 120) continue;
            downSince[s] = 0;
            const uintptr_t nr = slot[next];
            auto* b = reinterpret_cast<uint8_t*>(nr);
            const float x = Read<float>(pt + 0x50);
            reinterpret_cast<void (*)(uintptr_t)>(0x140624BE0)(pt);   // the K.O.'d form leaves the field
            const uint8_t ordOld = Read<uint8_t>(pt + 0x569);
            *reinterpret_cast<uint8_t*>(pt + 0x569) = b[0x569];
            b[0x569] = ordOld;
            slot[next] = pt;
            slot[0] = nr;
            b[0] = 1;
            *reinterpret_cast<uint32_t*>(nr + 4) = 1;
            reinterpret_cast<void (*)(uintptr_t)>(0x140623680)(nr);
            b[0x2A1] = 0x3C;
            b[0] = 1; b[4] = 1; b[5] = 0;
            reinterpret_cast<void (*)(uintptr_t, uint8_t)>(0x140635AD0)(nr, 0);
            b[0x170] = 1;
            *reinterpret_cast<float*>(nr + 0x50) = x;
            *reinterpret_cast<float*>(nr + 0x54) = Read<float>(nr + 0x574);
            Log("abyss: side %d point (ch %02X) K.O.'d -> next in: ch %02X (boss chain)", s + 1, Read<uint8_t>(pt + 1), b[1]);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Heroes can be carried past the screen edges by juggles / knockback (seen: Ruby knocked off-screen while
// the last opponent couldn't reach her). Every on-screen hero is kept inside the zoomed view, x within the
// clamp half width minus a margin.
void KeepInView() {
    if (!g_ffa || !g_pointFix || !FightPhase() || !g_clampHalf) return;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        float cam = g_panHalf > 0.f ? g_camX : 0.f, lim = (g_arenaHalf > 0.f ? g_arenaHalf : *g_clampHalf) - 40.f;   // fixed arena (or around the panning camera)
        if (g_panHalf > 0.f) {   // ... and never past the stage's ends
            const float wl = g_panHalf - 40.f;
            const float lo = cam - lim > g_panC - wl ? cam - lim : g_panC - wl, hi = cam + lim < g_panC + wl ? cam + lim : g_panC + wl;   // (the range [lo, hi] as cam -/+ lim)
            cam = (lo + hi) * 0.5f; lim = hi > lo ? (hi - lo) * 0.5f : 0.f;
        }
        static uint64_t lastBounce[6] = {};
        for (int i = 0; i < 6; i++) {
            uintptr_t r = Rec(st, i);
            auto* b = reinterpret_cast<uint8_t*>(r);
            if (!b[0] || Read<uint16_t>(r + game::kCharHealth) == 0) continue;
            auto& x = *reinterpret_cast<float*>(r + 0x50);
            // Wall bounce (TheSplitScreenGuy 2026-11-22: fights piled up in the corners): a hero flying from a hit (state
            // +0x05 == 3, in the air or in the knockdown flight +0x280 0x20) that reaches the view edge while
            // still moving outward bounces back towards the centre: x speed +0x78 reversed (80%), its slow-down
            // +0x84 reversed with it, a small upward pop (+0x7C). Once per 20 frames per hero.
            auto& vx = *reinterpret_cast<float*>(r + 0x78);
            auto& ax = *reinterpret_cast<float*>(r + 0x84);
            auto& vy = *reinterpret_cast<float*>(r + 0x7C);
            bool flying = b[5] == 3 && (Read<float>(r + 0x54) > 1.f || b[0x280] == 0x20);
            bool atLeft = x <= cam - lim + 2.f && vx < -0.5f, atRight = x >= cam + lim - 2.f && vx > 0.5f;
            if (flying && (atLeft || atRight) && g_frame - lastBounce[i] > 20) {
                if (!PinWall(i, r)) {
                    vx = -vx * 0.8f;
                    ax = -ax;
                    if (vy < 6.f) vy = 6.f;
                }
                lastBounce[i] = g_frame;
                static int logged = 0;
                if (logged++ < 20) Log("clash: rec%d (ch %02X) bounced off the %s wall", i, b[1], atLeft ? "left" : "right");
            }
            if (x < cam - lim) x = cam - lim;
            if (x > cam + lim) x = cam + lim;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// The turn of the whole sprite (+0x64, 0x8000 = upside down) and its pivot (+0x68 / +0x6A): the throw code sets them on the
// one being thrown and clears them when the throw ends. A hero knocked out or freed mid-throw kept them and came back
// upside down (TheSplitScreenGuy 2026-12-26: Wolverine). Called wherever the mod puts a hero back on the field.
void Upright(uintptr_t r, int i) {
    const uint32_t turn = Read<uint32_t>(r + 0x64), pivot = Read<uint32_t>(r + 0x68);
    if (!turn && !pivot) return;
    *reinterpret_cast<uint32_t*>(r + 0x64) = 0;
    *reinterpret_cast<uint32_t*>(r + 0x68) = 0;
    Log("clash: rec%d was still turned (%X, pivot %X) from a throw: upright again", i, turn, pivot);
}
// Its standing picture (animation 0/0), at rest. The neutral entry FUN_140623680 wipes the last action (+0x281), so action 0 looks like "already
// standing" to the game: a hero back from the void kept the last picture of its fall, head down, until it did something
// (TheSplitScreenGuy 2026-12-27: Iron Man "upside down for a couple seconds", Thanos "stuck"), and its falling speed.
void StandPicture(uintptr_t r, int i) {
    if (vsel::IsBoss(Read<uint8_t>(r + 1)) || !Read<uintptr_t>(r + 0x1C0)) return;
    const int group = Read<uint8_t>(r + 0x1A1), anim = Read<uint8_t>(r + 0x1A0);
    if (group || anim) Log("clash: rec%d comes back: picture %d/%d (speed %.1f) -> standing", i, group, anim, Read<float>(r + 0x7C));
    for (const int o : {0x78, 0x7C, 0x84, 0x88}) *reinterpret_cast<float*>(r + o) = 0.f;
    reinterpret_cast<void (*)(uintptr_t, uint8_t, uint8_t)>(0x1406120C0)(r, 0, 0);
}
// A living hero knocked far enough out of the game's normal view gets parked by the game itself (its
// "partner leaves the screen" routine: +0x00 = 0, x = wall Â± 107; seen: Ruby at 89% parked at x -1387, so
// the round could never end). In a Hero Clash fight such a hero comes straight back: the round-start
// neutral entry (as in Spawn), just inside the view on the side it left.
void ReturnParked() {
    if (!g_ffa || !g_pointFix || !FightPhase() || !g_clampHalf) return;
    using InitFn = void (*)(uintptr_t);
    using ActFn = void (*)(uintptr_t, uint8_t);
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        static int hidden[6] = {};
        for (int i = 0; i < 6; i++) {
            uintptr_t r = Rec(st, i);
            auto* b = reinterpret_cast<uint8_t*>(r);
            if (Read<uint16_t>(r + game::kCharHealth) == 0) { hidden[i] = 0; continue; }
            // Also: on the field but not drawn for 30 frames = frozen in the snapback "leave for the next
            // partner" hit state (+0x05 / +0x06 = 3 / 4; seen: Cable snapped by his teammate Cap, frozen
            // invisible at y 21, no partner left to come in) -> the same neutral entry, where it was.
            // Also: a throw that never finishes (TheSplitScreenGuy 2026-11-22: Wolverine (Bone) held his teammate Spiral -
            // thrower +0x05 = 1 / action 0x1E, victim +0x05 = 2 / action 0x1F, both darkened, animation frame
            // +0x1A0 frozen; the game's throw code expects the other team). Thrower or victim whose action and
            // frame stay the same for 2 s (no super freeze running) -> the same neutral entry, where it is.
            // 2026-12-26 (TheSplitScreenGuy: "some throws might take longer than 2 seconds"): +0x1A0 / +0x1A1 only name the animation, set
            // when it starts (FUN_1406120C0), and this runs twice a frame: every throw was ended after 1 s, long ones cut short
            // (Guile, Rogue, Wolverine on the ground: always). What moves is the script pointer +0x198 and the frame's data and
            // timers +0x184..+0x197. Now: all of that and the place unchanged for 1.25 s (longest stop in a real throw: 37 frames), or 15 s in one throw.
            constexpr int kThrowStill = 75, kThrowMax = 900, kHitStill = 60;
            static uint64_t lastSig[6] = {}, seenAt[6] = {};
            static int still[6] = {}, held[6] = {};
            uint64_t sig = (uint64_t(b[0x280]) << 24) | (uint64_t(b[5]) << 16) | (uint64_t(b[6]) << 8) | b[7];
            for (const uint64_t v : {Read<uint64_t>(r + 0x198), Read<uint64_t>(r + 0x184), Read<uint64_t>(r + 0x18C), uint64_t(Read<uint32_t>(r + 0x194)), Read<uint64_t>(r + 0x50), uint64_t(Read<uint16_t>(r + game::kCharHealth))})
                sig = (sig ^ v) * 0x100000001B3ull;
            const bool tick = seenAt[i] != g_frame;   // (once a frame)
            seenAt[i] = g_frame;
            // Not while a black screen is up (2026-12-26): the Raging Demon holds its victim just over 2 s, so the victim was
            // set free 4 frames before the final hit: no damage, no K.O. The black screen always ends with the move.
            bool throwState = b[0] && (b[5] == 2 || (b[5] == 1 && b[0x280] == 0x1E)) && Read<uint8_t>(st + 0x324E6) == 0 &&
                              !hyperbg::BlackScreenNow();
            // Also (TheSplitScreenGuy 2026-12-12: "one of the guiles is stuck in a hit pose" - a Guile left behind by a teammate
            // throw the code above ended): +0x05 = 3, action 0x20, frame AND position frozen although it has a
            // flying speed (x -10 / y 9.9, gravity -0.8) - its hit reaction no longer runs. A real flying hit always
            // moves, so frozen position + non-zero speed for 2 s = stuck.
            static float lastX[6] = {}, lastY[6] = {};
            const float px = Read<float>(r + 0x50), py = Read<float>(r + 0x54);
            const bool moving = Read<float>(r + 0x78) != 0.f || Read<float>(r + 0x7C) != 0.f;
            bool frozenHit = b[0] && b[5] == 3 && moving && px == lastX[i] && py == lastY[i] && Read<uint8_t>(st + 0x324E6) == 0;
            lastX[i] = px; lastY[i] = py;
            if (tick) {
                held[i] = throwState ? held[i] + 1 : 0;
                still[i] = (throwState || frozenHit) && sig == lastSig[i] ? still[i] + 1 : 0;
                lastSig[i] = sig;
                if (throwState && b[5] == 2) {   // being held: as long as the thrower's move goes on, it is not stuck
                    const uintptr_t by = Read<uintptr_t>(r + 0x250);
                    for (int t = 0; t < 6; t++)
                        if (t != i && Rec(st, t) == by && Read<uint8_t>(by) && Read<uint8_t>(by + 5) == 1 && Read<uintptr_t>(by + 0x240) == r) still[i] = (std::min)(still[i], still[t]);
                    // Held by a piece of a hyper that still goes on (+0x270 = what holds it, its +0x28 = whose): not stuck either. Felicia's
                    // helpers pummel for 80 frames without moving the victim; it was set free 6 frames before the last blow (2026-12-28).
                    uintptr_t holder = Read<uintptr_t>(r + 0x270);
                    for (int hop = 0; hop < 2 && holder; hop++) {
                        for (int t = 0; t < 6; t++)
                            if (t != i && Rec(st, t) == holder && Read<uint8_t>(holder) && Read<uint8_t>(holder + 0x280) == 0x1D) still[i] = 0;
                        if (holder >= Rec(st, 0) && holder < Rec(st, 0) + 6 * game::kSideBlockStride) break;
                        holder = Read<uintptr_t>(holder + 0x28);
                    }
                }
            }
            const bool over = throwState ? still[i] >= kThrowStill || held[i] >= kThrowMax : frozenHit && still[i] >= kHitStill;
            bool stuck = false;
            if (b[0]) {
                // only in that exact hit state (a hidden victim of a throw etc. is left alone)
                hidden[i] = b[0x170] || b[5] != 3 || b[6] != 4 ? 0 : hidden[i] + 1;
                if (hidden[i] < 45 && !over) continue;
                if (over)
                    Log("clash: rec%d (ch %02X) stuck in a %s (+0x05 %d, action %02X): still for %d frames, %d in all", i, b[1], b[5] == 3 ? "frozen hit" : "throw", b[5], b[0x280], still[i], held[i]);
                stuck = true;
                still[i] = held[i] = 0;
            }
            hidden[i] = 0;
            float keepX = Read<float>(r + 0x50);
            float side = keepX < 0.f ? -1.f : 1.f;
            float arena = g_arenaHalf > 0.f ? g_arenaHalf : *g_clampHalf;
            if (g_panHalf > 0.f) side = keepX < g_camX ? -1.f : 1.f;
            b[0] = 1;
            *reinterpret_cast<uint32_t*>(r + 4) = 1;
            Upright(r, i);
            reinterpret_cast<InitFn>(0x140623680)(r);
            b[0x2A1] = 0x3C;
            b[0] = 1;
            b[4] = 1;
            b[5] = 0;
            reinterpret_cast<ActFn>(0x140635AD0)(r, 0);
            StandPicture(r, i);
            b[0x170] = 1;
            float backX = stuck ? keepX : ReentryX(st, i, (g_panHalf > 0.f ? g_camX : 0.f) + side * (arena - 120.f)), backY = 0.f;
            Footing(backX, backY);
            *reinterpret_cast<float*>(r + 0x50) = backX;
            *reinterpret_cast<float*>(r + 0x54) = backY;
            Log("clash: rec%d (ch %02X) was %s with %d health -> back on the field", i, b[1],
                stuck ? "stuck invisible" : "parked", Read<uint16_t>(r + game::kCharHealth));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// The pinball (see HoldSolids): about a second for both walls, whatever the zoom. Hero Clash and Team Play only
// (TheSplitScreenGuy); the arcade's Team Brawl shares this code: a plain knockdown there.
void PinStart(int i, uintptr_t r) {
    Pin& p = g_pin[i];
    p = Pin();
    if (Read<uint16_t>(r + game::kCharHealth) && g_clampHalf && FightPhase() && selgame::HeroClash() && !selgame::ArcadeLaunch()) {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr), by = Read<uintptr_t>(r + 0x250);
        const float x = Read<float>(r + 0x50), half = 320.f * g_zoom, mid = g_camX;   // (what the screen shows now, not the arena: a slam nobody sees is none)
        float from = x;
        for (int j = 0; j < 6; j++) if (j != i && Rec(st, j) == by) from = Read<float>(by + 0x50);
        p.walls = 2;
        p.dir = std::fabs(x - from) > 1.f ? (x > from ? 1.f : -1.f) : Read<uint8_t>(r + 0x174) ? -1.f : 1.f;
        p.y = Read<float>(r + 0x54);
        p.x0 = x;
        p.full = 2.f * half - 120.f;
        p.len = (std::max)(std::fabs(mid + p.dir * half - x) - 60.f, 60.f);
        p.lift = (std::max)(155.f, (std::min)(half * 0.43f, 395.f));
        p.speed = (std::fabs(mid + p.dir * half - x) + 2.f * half) / 60.f;
        p.speed = (std::max)(20.f, (std::min)(p.speed, 50.f));
        p.at = g_frame;
    }
    Log("clash: rec%d (ch %02X) hit by a snapback: %s at %.0f a frame, stays in the match", i, Read<uint8_t>(r + 1), p.walls ? "pinball" : "knockdown", p.dir * p.speed);
}
// Hurt boxes with a launch height (TheSplitScreenGuy 2026-12-27, the highway: cars send heroes flying): once the hit stop is over and the
// flight has begun, the upward speed that reaches this height with the flight's own gravity. The sideways speed stays.
void LiftFly() {
    if (!g_ffa || !FightPhase()) { for (float& l : g_lift) l = 0.f; return; }
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        for (int i = 0; st && i < 6; i++) {
            if (g_lift[i] <= 0.f) continue;
            const uintptr_t r = Rec(st, i);
            const auto* b = reinterpret_cast<uint8_t*>(r);
            if (!b[0] || g_frame - g_liftAt[i] > 60) { g_lift[i] = 0.f; continue; }
            const float vy = Read<float>(r + 0x7C), g = std::fabs(Read<float>(r + 0x88));
            if (b[0x22C] || b[5] != 3 || !b[6] || vy < 0.5f || g < 0.05f) continue;
            const float up = (std::min)(std::sqrt(2.f * g * g_lift[i]), 60.f);
            Log("clash: rec%d launched %.0f high: speed %.1f, %.1f -> %.1f (gravity %.2f, frame %d)", i, g_lift[i], Read<float>(r + 0x78), vy, up, g, int(g_frame - g_liftAt[i]));
            *reinterpret_cast<float*>(r + 0x7C) = up;
            g_lift[i] = 0.f;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
void PinFly() {
    if (!g_ffa || !FightPhase() || !selgame::HeroClash()) {
        for (Pin& p : g_pin) p.walls = 0;
        return;
    }
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        for (int i = 0; st && i < 6; i++) {
            const uintptr_t r = Rec(st, i);
            const auto* b = reinterpret_cast<uint8_t*>(r);
            Pin& p = g_pin[i];
            if (!p.walls) continue;
            const bool stop = b[0x22C] != 0;   // hit stop: of this hit (not flying yet), or it was hit again on the way: that hit takes over
            if (!b[0] || b[5] != 3 || !Read<uint16_t>(r + game::kCharHealth) || (stop && p.flying) || g_frame - p.at > 240) {
                p.walls = 0;
            } else if (!stop) {
                p.flying = true;
                *reinterpret_cast<float*>(r + 0x78) = p.dir * p.speed;
                *reinterpret_cast<float*>(r + 0x84) = 0.f;
                // An arc (TheSplitScreenGuy: "add some vertical lift"): up into the first wall, over the top to the second one, a little lower there
                const float way = (std::fabs(Read<float>(r + 0x50) - p.x0) + p.speed) / p.len, f = way < 1.f ? way : 1.f;
                const float to = p.walls == 2 ? p.y + p.lift * std::sin(1.5708f * f) : p.y + p.lift * (0.75f * std::sin(3.1416f * f) - 0.3f * f);
                *reinterpret_cast<float*>(r + 0x7C) = (std::max)(-30.f, (std::min)(to - Read<float>(r + 0x54), 34.f));
                if ((Read<float>(r + 0x50) - g_camX) * p.dir >= 320.f * g_zoom - 60.f) PinWall(i, r);   // the edge of the picture (the arena's end or a box may come first)
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Lives (future-work item 21): before the fight every fighter gets (Lives - 1) lives left; a K.O.'d hero with
// lives left comes back 5 s (300 frames) after going down (ClearKoed took it off the field at 2 s): full health,
// the mid-fight neutral entry (as Spawn / ReturnParked), on the side away from the others, one life fewer.
uint64_t g_koAt[6] = {};
void Respawn(uintptr_t st, int i) {
    using InitFn = void (*)(uintptr_t);
    using ActFn = void (*)(uintptr_t, uint8_t);
    uintptr_t r = Rec(st, i);
    auto* b = reinterpret_cast<uint8_t*>(r);
    float sum = 0.f;
    int n = 0;
    for (int j = 0; j < 6; j++) {
        if (j == i || !Read<uint8_t>(Rec(st, j)) || Read<uint16_t>(Rec(st, j) + game::kCharHealth) == 0) continue;
        sum += Read<float>(Rec(st, j) + 0x50);
        n++;
    }
    const float center = g_panHalf > 0.f ? g_camX : 0.f;
    const float arena = g_arenaHalf > 0.f ? g_arenaHalf : (g_clampHalf ? *g_clampHalf : 320.f);
    const float side = n && sum / n > center ? -1.f : 1.f;
    *reinterpret_cast<uint16_t*>(r + game::kCharHealth) = 144;
    *reinterpret_cast<uint16_t*>(r + game::kCharRedHealth) = 144;
    b[0] = 1;
    *reinterpret_cast<uint32_t*>(r + 4) = 1;
    Upright(r, i);
    reinterpret_cast<InitFn>(0x140623680)(r);
    b[0x2A1] = 0x3C;
    b[0] = 1;
    b[4] = 1;
    b[5] = 0;
    reinterpret_cast<ActFn>(0x140635AD0)(r, 0);
    StandPicture(r, i);
    b[0x170] = 1;
    // The stage's spawn points: a random one in view that keeps its distance from the living heroes (300, or most of what the
    // freest one has), another one than last time where there is a choice (2026-12-26; before: always the freest one).
    int at = -1;
    float apart = -1.f, room[32];
    static int lastAt[6] = {-1, -1, -1, -1, -1, -1};
    for (float& q : room) q = -1.f;
    if (g_spawnN) g_spawnN = customstage::MatchSpawns(g_spawn, 32);   // (this floor's)
    for (int k = 0; k < g_spawnN; k++) {
        const float sx = g_spawn[2 * k], sy = g_spawn[2 * k + 1];
        if ((g_killN || g_noFloor) && [&] { const RealGround real; return Support(sx, sy + 40.f) <= kPit; }()) continue;   // (its ground is gone: a switched-off box)
        if (std::fabs(sx - center) > arena - 60.f || (g_panHalf > 0.f && std::fabs(sx - g_panC) > g_panHalf - 60.f)) continue;
        float d = 1e9f;
        for (int j = 0; j < 6; j++) {
            if (j == i || !Read<uint8_t>(Rec(st, j)) || Read<uint16_t>(Rec(st, j) + game::kCharHealth) == 0) continue;
            const float dx = Read<float>(Rec(st, j) + 0x50) - sx, dy = Read<float>(Rec(st, j) + 0x54) - sy, dd = std::sqrt(dx * dx + dy * dy);
            if (dd < d) d = dd;
        }
        room[k] = d;
        if (d > apart) { apart = d; at = k; }
    }
    if (at >= 0) {
        int good[32], ng = 0;
        for (int k = 0; k < g_spawnN; k++) if (room[k] >= (std::min)(300.f, apart * 0.7f) && k != lastAt[i]) good[ng++] = k;
        if (ng) at = good[Rnd() % ng];
        lastAt[i] = at;
        float x = FreeX(g_spawn[2 * at], g_spawn[2 * at + 1]), y = g_spawn[2 * at + 1];
        Footing(x, y);
        *reinterpret_cast<float*>(r + 0x50) = x;
        *reinterpret_cast<float*>(r + 0x54) = GroundAt(r, x, y);
        Log("clash: rec%d comes back at spawn point %d: %.0f, %.0f", i, at + 1, x, Read<float>(r + 0x54));
    } else {
        float x = ReentryX(st, i, center + side * (arena - 120.f)), y = 0.f;
        Footing(x, y);
        *reinterpret_cast<float*>(r + 0x50) = x;
        *reinterpret_cast<float*>(r + 0x54) = g_killN || g_noFloor ? y : Read<float>(r + 0x574);
    }
    selgame::SetClashLivesLeft(i, selgame::ClashLivesLeft(i) - 1);
    Log("clash: rec%d (ch %02X) back in with a new life (%d left after this one)", i, b[1], selgame::ClashLivesLeft(i));
}
void Lives() {
    const int L = selgame::ClashLives();
    uintptr_t st = 0;
    int ph = 0;
    __try {
        st = g_ffa && g_pointFix && InMatch() ? Read<uintptr_t>(game::kStatePtr) : 0;
        ph = st ? Read<uint8_t>(st + 0x324E0) : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        st = 0;
    }
    if (!st || ph < 4) {   // before the fight (or no Hero Clash fight): full lives
        for (int i = 0; i < 6; i++) {
            const int want = selgame::ClashSeat(i) ? L - 1 : 0;
            if (selgame::ClashLivesLeft(i) != want) selgame::SetClashLivesLeft(i, want);
            g_koAt[i] = 0;
        }
        return;
    }
    if (L <= 1 || ph != 4) return;
    __try {
        for (int i = 0; i < 6; i++) {
            if (Read<uint16_t>(Rec(st, i) + game::kCharHealth) > 0) { g_koAt[i] = 0; continue; }
            if (selgame::ClashLivesLeft(i) <= 0) continue;
            if (!g_koAt[i]) { g_koAt[i] = g_frame; continue; }
            if (g_frame - g_koAt[i] < 300) continue;
            g_koAt[i] = 0;
            Respawn(st, i);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("clash: respawn crashed (caught)");
    }
}
// Abyss forms stuck mid-fight (TheSplitScreenGuy 2026-12-20: Abyss 3 went into a pose - his win pose or a three-headed one -
// in the middle of a Hero Clash and stayed in it the whole match). The boss code waits for things a free-for-all never
// gives it (an opponent team's next point, the round's end). During the fight (phase 4) an Abyss form in its win pose
// (action 0x15, seen 2026-12-21 in abysstest: s5 0 / action 15 at the real win) or holding any move with the same
// animation frame for 4 s is put back to neutral (the game's own action 0, as Respawn does).
void AbyssUnstick() {
    static uint32_t lastSig[6] = {};
    static int still[6] = {};
    uintptr_t st = 0;
    __try {
        st = g_ffa && g_pointFix && FightPhase() ? Read<uintptr_t>(game::kStatePtr) : 0;
        for (int i = 0; i < 6; i++) {
            const uintptr_t r = st ? Rec(st, i) : 0;
            if (!r || !Read<uint8_t>(r) || !vsel::IsBoss(Read<uint8_t>(r + 1)) || !Read<uint16_t>(r + game::kCharHealth)) { still[i] = 0; continue; }
            uint8_t* b = reinterpret_cast<uint8_t*>(r);
            const uint8_t act = b[0x280];
            const uint32_t sig = uint32_t(act) | uint32_t(b[5]) << 8 | uint32_t(b[0x1A0]) << 16 | uint32_t(b[0x1A1]) << 24;
            still[i] = act && b[5] != 2 && !b[0x310] && sig == lastSig[i] ? still[i] + 1 : 0;
            lastSig[i] = sig;
            // (the editor: Abyss 3's animation group 21 = its win poses, one ending on frame 183 held 255 ticks)
            const bool winPose = (act == 0x15 || (b[1] == 0x1A && b[0x1A1] == 21)) && b[5] == 0;
            // (TheSplitScreenGuy 2026-12-21: no "held one frame too long" rule - some frames legitimately hold; only the win pose)
            if (!winPose) continue;
            Log("clash: rec%d (ch %02X) in its win pose mid-fight (state %u, action %02X, anim %u/%u) -> back to neutral", i, b[1],
                b[5], act, b[0x1A1], b[0x1A0]);
            b[5] = 0;
            reinterpret_cast<void (*)(uintptr_t, uint8_t)>(0x140635AD0)(r, 0);
            still[i] = 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Hero Clash results (TheSplitScreenGuy 2026-12-20: "placings + stats"): per record, from the fight's start (phase 4) on,
// damage taken (every health drop, each life counted), lives lost, and when it was out for good (health 0, no life left).
// The places: still standing by lives + health (as selui WinningRecord), then the out ones, last out first.
struct Stat { bool seat = false; int dmg = 0, livesLost = 0, outOrder = 0, prevHp = -1, startHp = 0, lives = 0, kos = 0, by = -1; };   // lives: extra lives left, as last seen in the fight (Lives() refills them after it)
// K.O.s (TheSplitScreenGuy 2026-12-26: "we should also accurately count kos"). Every damage routine of the game (hits, projectiles,
// throws, hypers) reads the attacking hero from the victim's +0x250, and the K.O. itself copies it to S+0x324F0: that hero
// gets the K.O. "by" = who hit it last, kept until it stands on the ground again on its own: knocked off a floating stage or into
// a kill box, it is that hero's K.O. too. Jumping off by itself, or a hurt box alone: nobody's.
Stat g_stat[6];
int g_outCount = 0;
void Stats() {
    uintptr_t st = 0;
    int ph = 0;
    __try {
        st = g_ffa && g_pointFix && InMatch() ? Read<uintptr_t>(game::kStatePtr) : 0;
        ph = st ? Read<uint8_t>(st + 0x324E0) : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        st = 0;
    }
    // (kept after the fight: the winner screen reads them; cleared at the next fight's first frame)
    static bool before = true;
    // (the last K.O. can move the phase on to 5 in the same frame: its first frames are still looked at)
    static int late = 0, faceAt = 1000;
    if (ph == 4) late = 10;
    if (!st || (ph != 4 && (ph != 5 || late <= 0))) { if (st && ph < 4) before = true; return; }
    if (ph == 5) late--;
    if (before) {
        before = false;
        for (int i = 0; i < 6; i++) { g_stat[i] = Stat(); g_ownKo[i] = false; }
        g_outCount = 0;
        faceAt = 0;
    }
    if (faceAt < 1000 && ++faceAt >= 120 && faceAt < 150 && faceAt % 5 == 0) { const int f = (faceAt - 120) / 5; if (g_stat[f].seat) selui::KeepFace(f); }   // (one at a time: each is read back from the graphics card)
    __try {
        for (int i = 0; i < 6; i++) {
            Stat& s = g_stat[i];
            const uintptr_t r = Rec(st, i);
            const int hp = Read<uint16_t>(r + game::kCharHealth);
            if (s.prevHp < 0) {   // first fight frame: who is in
                s.seat = Read<uint8_t>(r) != 0 && hp > 0;
                s.prevHp = hp; s.startHp = hp;
                continue;
            }
            if (!s.seat) continue;
            const int state = Read<uint8_t>(r + 5);
            if (state == 2 || state == 3 || (hp < s.prevHp && !g_ownKo[i])) {   // thrown / hit / losing health: by whom
                const uintptr_t a = Read<uintptr_t>(r + 0x250);
                for (int j = 0; j < 6; j++) if (j != i && a == Rec(st, j)) s.by = j;
            } else if (state == 0 && hp > 0 && Read<uint8_t>(r + 0x2A9) != 2) s.by = -1;   // on its feet again
            if (hp < s.prevHp) {
                s.dmg += s.prevHp - hp;
                if (hp == 0) {
                    if (s.by >= 0 && g_stat[s.by].seat) g_stat[s.by].kos++;
                    Log("clash: K.O. of rec%d %s rec%d%s", i, s.by >= 0 ? "by" : "by nobody,", s.by >= 0 ? s.by : i, g_ownKo[i] ? " (fell / kill box)" : "");
                    s.by = -1;
                    if (selgame::ClashLivesLeft(i) > 0) s.livesLost++;
                    else if (!s.outOrder) { s.livesLost++; s.outOrder = ++g_outCount; }
                }
            }
            g_ownKo[i] = false;
            s.prevHp = hp;
            s.lives = selgame::ClashLivesLeft(i);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
}  // namespace clash
// For selui's results table: record r's place (1 = winner; 0 = not in this fight), damage taken, health left, lives left.
bool ClashResultImpl(int r, int* place, int* dmg, int* hp, int* lives) {
    using namespace clash;
    if (r < 0 || r >= 6 || !g_stat[r].seat) return false;
    // (the health / lives seen in the fight's last frame: after it the game and Lives() change them)
    int score[6];
    for (int i = 0; i < 6; i++) {
        const int h = g_stat[i].prevHp > 0 ? g_stat[i].prevHp : 0;
        // still in: lives x 144 + health (a big base above any out one); out: the later out, the higher
        score[i] = !g_stat[i].seat ? -1 : g_stat[i].outOrder ? g_stat[i].outOrder : 100000 + g_stat[i].lives * 144 + h;
        if (i == r) *hp = h;
    }
    int p = 1;
    if (selgame::BossClash()) {   // two sides: 1st = the side that won (time over: the bigger share of health, as JudgeBoss)
        int five = 0, one = 0;
        for (int i = 0; i < 6; i++) (i == selgame::kBossRec ? one : five) += g_stat[i].prevHp > 0 ? g_stat[i].prevHp : 0;
        const bool bossWon = one * selgame::BossChallengers() > five;
        p = bossWon == (r == selgame::kBossRec) ? 1 : 2;
    } else
        for (int i = 0; i < 6; i++) if (i != r && score[i] > score[r]) p++;
    *place = p;
    *dmg = g_stat[r].dmg;
    *lives = g_stat[r].lives;
    return true;
}
namespace clash {
void Force() {
    UndoHandOver();
    if (g_meterOn && InMatch()) {
        __try {
            uintptr_t st = Read<uintptr_t>(game::kStatePtr);
            if (st) MeterPoint(st);   // in case a re-init aimed them back at the team slot
            for (int i = 0; st && g_ffa && i < 6; i++)   // no tag hand-overs (see FighterFrame)
                *reinterpret_cast<uint8_t*>(st + game::kCharRecBase + i * game::kSideBlockStride + 0x364) = 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    FixStates();
    Retarget();
    EndFreezeSafety();
    ClearKoed();
    LiftFly(); PinFly();
    ReturnParked();
    Lives();
    Stats();
    BossTick();
    AbyssUnstick();
    KeepInView();
    HoloCarry();
    HoldSolids();
    StickyEdges();
    KillPits();
    EndHeldRush();
    if (!g_hold && !g_order0) return;
    if (!Enabled()) { g_hold = g_order0 = false; return; }
    if (!InMatch()) return;   // never touch the records at the select screen
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        for (int i = 0; i < 6; i++) {
            auto* b = reinterpret_cast<uint8_t*>(Rec(st, i));
            if (g_hold && Read<uint16_t>(Rec(st, i) + game::kCharHealth) > 0) b[0] = 1;
            if (g_order0 && b[2] == 0) b[0x569] = 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Camera experiments (E4): DAT_14097D594 = 320.0 = half the screen width in world units (camera edges
// S+0x6990/6994 = cam x -/+ it, ~220 readers). SetHalfWidth patches the constant (rdata, restored by
// "half 320"); g_camLock keeps camera x (S+0x6914 + its smoothing copy S+0x6A18 + target S+0x69B4) fixed.
constexpr uintptr_t kHalfWidth = 0x14097D594;
int g_camLock = 9999;
float g_zoom = 1.f;   // draw-time zoom-out factor (ZoomFrame), 1 = off
void SetHalfWidth(float v) {
    DWORD old;
    if (!VirtualProtect(reinterpret_cast<void*>(kHalfWidth), 4, PAGE_READWRITE, &old)) return;
    *reinterpret_cast<float*>(kHalfWidth) = v;
    VirtualProtect(reinterpret_cast<void*>(kHalfWidth), 4, old, &old);
    Log("clash: half screen width -> %.0f", v);
}
// Camera block (FUN_14061CE90 + handlers): position x / y / z = S+0x6914 / 6918 / 691C (targets 69B4 / 69B8
// / 69BC, smoothing copies 6A18 / 6A1C / 6A20); look-at x / y / z = 695C / 6960 / 6964 (targets 69C0 / 69C4
// / 69C8, copies 6A24 / 6A28 / 6A2C). Look-at x != position x is the sideways pivot towards the fighters.
// CamLock runs right after the game's camera update (CamUpdate hook): position and look-at x pinned to
// g_camLock, both y to g_camY (straight ahead, no pitch), edges to the stage walls when zoomed out.
float g_camY = 9999.f;   // camera height, 9999 = the game's (normal 95)
// A custom stage's breaking floor (customstage RunFloorBreak, TheSplitScreenGuy 2026-12-13 COTA Mojo World): the camera this far
// above g_camY while the heroes fall to the next floor (it rides the fall down; the ground shift and the zoom ignore it)
// (Simultaneous, 2026-12-23: one per match, so one match's fall doesn't move the others' cameras or heroes. FallKey: the match
// whose state is in the game's block; 3 = a normal match)
int FallKey() { const int m = simul::Active() ? simul::LiveMatch() : 3; return m >= 0 && m < 3 ? m : 3; }
struct FallState { float cam = 0.f; bool reg = false; float y = 95.f, lookY = 95.f, top = 0.f, bot = 0.f; } g_falls[4];
FallState& Fall() { return g_falls[FallKey()]; }
// The same fall in a regular match (TheSplitScreenGuy 2026-12-16): the game's own camera, with its height (position, look-at, the
// vertical edges) held at what it was when the floor broke + Fall().cam (RegFallCam, from CamLock). x stays the game's.
void RegFallCam() {
    if (!Fall().reg) return;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        auto F = [st](uintptr_t off) -> float& { return *reinterpret_cast<float*>(st + off); };
        F(0x6918) = F(0x6A1C) = F(0x69B8) = Fall().y + Fall().cam;
        F(0x6960) = F(0x6A28) = F(0x69C4) = Fall().lookY + Fall().cam;
        F(0x6998) = Fall().top + Fall().cam;
        F(0x699C) = Fall().bot + Fall().cam;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
float g_shiftY = 0.5f;    // NDC the world is moved up by (debug "shifty <percent>")
bool g_dynCam = false;     // Hero Clash: Smash-style camera (zoom + pan follow the heroes)
float g_camX = 0.f;        // dynamic camera x (pans inside the arena)
// Floating stages (no floor; TheSplitScreenGuy 2026-12-26, Tidebreak: "the camera usually keeps the bottom part of the platform in
// view, keeping the upper bound really tight for the fighters"): the view is anchored on height 0, but the deck is ~300 up. The
// camera rides g_deckCam higher: kDeckUnder of the platform stays in view, lower again while a living hero is under it (a fall, a
// flight back), and not at all at the widest view (the backgrounds are drawn for that one). As Fall().cam: the ground shift
// ignores it. The slope kDeckSlope (lift per zoom step) keeps lift <-> zoom from chasing each other (its product with 1 / 314 < 1).
float g_deckCam = 0.f;
constexpr float kDeckUnder = 110.f, kDeckSlope = 150.f, kDeckHead = 60.f;
// Smash-style camera (TheSplitScreenGuy 2026-11-22): the draw zoom eases between kZoomMin (heroes close together on the
// ground) and kZoomMax (the whole arena), just enough to keep every standing hero in frame with a margin,
// and the camera x pans to their middle (translation only, never a pivot). The arena itself stays fixed
// (x 0 -/+ g_arenaHalf, from the 3x view). Ground NDC = kGroundNdc at every zoom: unzoomed ground =
// -0.00417 x height - 0.411 (from "-0.00139 x height - 0.137 + shift" at 3x), so shift = G - g1 / zoom.
constexpr float kZoomMax = 3.f, kZoomMin = 1.7f, kGroundNdc = -0.46f;
// Per stage (TheSplitScreenGuy 2026-12-09): a custom stage's "maxWidth" caps the zoom-out (small converted arcade stages showed
// their edges at 3x); the arena (g_arenaHalf, from the widest view) follows. Set by CameraOn, kZoomMax otherwise.
float g_zoomMax = kZoomMax;
// ... and its "minWidth" how close the camera comes when the heroes stand together (TheSplitScreenGuy 2026-12-26: "i dont want the
// camera to be zoomed in as much when the fighters are concentrated in one side"). kZoomMin otherwise, never past the widest view.
float g_zoomMin = kZoomMin;
float DeckLift(float lowest) {
    if (!g_noFloor || !g_spawnN) return 0.f;
    float deck = 1e9f;
    for (int i = 0; i < g_spawnN; i++) deck = (std::min)(deck, g_spawn[2 * i + 1]);
    return (std::max)(0.f, (std::min)((std::min)(deck - kDeckUnder, lowest - 40.f), kDeckSlope * (g_zoomMax - g_zoom)));
}
// Stages with several storeys (stage.json "cameraRise"; TheSplitScreenGuy 2026-12-27: "make the camera rise with them"): the view goes up
// so that the floor of the lowest living hero lies near the bottom of the screen. A jump doesn't move it (the floor a hero last
// stood on counts until he is under it); one hero further down brings it down again. It never shows anything above what the
// widest view shows from the ground (kViewTop per zoom step), so a stage needs no higher art for it.
bool g_rise = false;
constexpr float kRiseUnder = 60.f, kViewTop = 240.f * (1.f - kGroundNdc);
float RiseWant(float base) { return base > 1e8f ? g_deckCam : (std::max)(0.f, base - (g_noFloor ? kDeckUnder : kRiseUnder)); }
// (2026-12-23, user: "let a stage's Hero Clash camera go wider than 1920") a "maxWidth" over 1920 zooms out past 3x, up to here
// (3200). Stages without one, or with exactly 1920, stay at 3x.
constexpr float kZoomWide = 5.f;
// Half of the arena at the widest view: what it shows minus 80, inside the base stage's walls (+-1280) - but a stage that asks for
// more than 3x uses its whole view (the base walls would stop the heroes well inside the screen's edges).
float ArenaHalf(float zoom, float wall) {
    const float view = 320.f * zoom - 80.f;
    return zoom > kZoomMax + 0.001f || view < wall ? view : wall;
}
float GroundShift(float zoom, float camY) { return kGroundNdc - (-0.00417f * camY - 0.411f) / zoom; }
// The Hero Clash view (zoom, camera lock, HUD swap, panel) from the intro to the victory screen (TheSplitScreenGuy:
// switch only there). Team phase S+0x324E0 (trace 2026-11-22): 2..4 intro / fight, 5 = the last KO / time
// over, 6 = win pose, 9 = the last moments of the fight and then the victory screen.
bool ClashView() {
    if (!Enabled() || !InMatch()) return false;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        uint8_t ph = st ? Read<uint8_t>(st + 0x324E0) : 0;
        if (ph >= 2 && ph <= 6) return true;
        // 9 = after the win pose, then the victory screen: the fight is still shown while MvC2 mode byte [3]
        // is 3; it turns 4 when the victory screen starts (~40 frames in; the stage stops being drawn).
        uint8_t* mb = Read<uint8_t*>(game::kModePtr);
        // The step that turns it 4 still draws the fight, and that picture stays up while the victory screen loads (~80 ms):
        // it showed the game's own camera and health bars (2026-12-28), so the view is kept for that one frame.
        static uint64_t lastFight = 0;
        const bool fightMode = mb && (!ArcadeOn() || mb[2] == 2);
        if (fightMode && mb[3] == 3) lastFight = g_frame;
        else if (fightMode && mb[3] == 4 && lastFight && g_frame - lastFight <= 1) return true;
        // Arcade: the round end has phases a Versus fight skips (the game's own health bars and camera flashed up after
        // YOU WIN, 2026-12-26): the brawl's view stays on for the whole fight mode. A Versus fight has them too when a hero on 1P's
        // side wins (WINS / MAX COMBO / PLAY TIME, over a second of the game's own camera, seen 2026-12-28): same rule.
        if (ph >= 2 && fightMode && mb[3] == 3) {
            static int seen = 0;
            if (ph > 6 && ph != 9 && !(seen & (1 << (ph & 15)))) { seen |= 1 << (ph & 15); Log("clash: round end phase %d: view kept", ph); }
            return true;
        }
        // (Arcade: Start on the Continue screen is 02-01-03-03: no fight there, only the old panel over a white screen)
        return ph == 9 && mb && mb[3] == 3 && (!ArcadeOn() || mb[2] == 2);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void StageLimits(bool start);
void CamLock() {
    if (Fall().reg && !g_dynCam) { RegFallCam(); return; }
    if (g_camLock == 9999 || !ClashView()) return;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        auto F = [st](uintptr_t off) -> float& { return *reinterpret_cast<float*>(st + off); };
        float x = static_cast<float>(g_camLock);
        float lo, hi;
        if (g_dynCam && g_arenaHalf > 0.f && hyperbg::BlackScreenNow()) {
            x = g_camX;   // the Raging Demon's black screen: the view stays where it was until the fighters are back
        } else if (g_dynCam && g_arenaHalf > 0.f) {
            static unsigned limTick = 0;
            if (++limTick % 30 == 0) StageLimits(false);   // (a stage loaded / its widths saved mid-fight)
            float minX = 1e9f, maxX = -1e9f, maxY = 0.f, lowY = 1e9f, baseY = 1e9f, topY = 0.f;
            static float ownFl[6] = { 1e9f, 1e9f, 1e9f, 1e9f, 1e9f, 1e9f };   // ("cameraRise": the floor each hero last stood on)
            // A K.O.'d hero stays in the framing (x only) for ~2.5 s (TheSplitScreenGuy 2026-12-12: "the camera jerk a bit when a ko
            // happened"): dropping it at once swung the zoom / pan target right during the game's K.O. slow-down, when
            // this runs only every few frames, so the view moved in steps. Afterwards the camera eases over as usual.
            static unsigned camTick = 0, koTick[6] = {};
            ++camTick;
            for (int i = 0; i < 6; i++) {
                uintptr_t r = Rec(st, i);
                if (!Read<uint8_t>(r)) { koTick[i] = 0; ownFl[i] = 1e9f; continue; }
                const bool down = Read<uint16_t>(r + game::kCharHealth) == 0;
                if (down) ownFl[i] = 1e9f;
                else if (g_rise) {
                    const float ay = Read<float>(r + 0x54), fl = Read<float>(r + 0x574);
                    if (std::fabs(ay - fl) < 1.f) ownFl[i] = fl;
                    const float up = ay - Fall().cam, on = (std::min)(ay, ownFl[i]) - Fall().cam;
                    if (up > kVoidY) { baseY = (std::min)(baseY, on); topY = (std::max)(topY, up); }
                }
                if (!down) koTick[i] = 0;
                else if (!koTick[i]) koTick[i] = camTick;
                if (down && camTick - koTick[i] > 150) continue;
                float hx = Read<float>(r + 0x50), hy = Read<float>(r + 0x54) - Fall().cam - g_deckCam;   // (a fall, a floating stage: as seen by the riding camera)
                // (item 37, 2026-12-17: the camjitter probe showed a K.O.'d / hit hero's x shaking +-12 every tick - the
                // game's hit shake, 1143 / 1118 / 1143 ... - and the framing followed it: zoom and pan targets flipped
                // each tick. The framing uses the mean of a hero's last two x, which cancels that shake.)
                static float lastHx[6]; static unsigned lastHxTick[6];
                const float rawX = hx;
                if (lastHxTick[i] + 1 == camTick) hx = (hx + lastHx[i]) * 0.5f;
                lastHx[i] = rawX; lastHxTick[i] = camTick;
                const float extra = i == selgame::kBossRec ? BigSize() - 1.f : 0.f;   // (Boss Size: room for the bigger sprite)
                if (hx - extra * 90.f < minX) minX = hx - extra * 90.f;
                if (hx + extra * 90.f > maxX) maxX = hx + extra * 90.f;
                if (!down && hy + extra * 190.f > maxY) maxY = hy + extra * 190.f;
                if (!down && hy + g_deckCam > kVoidY && hy + g_deckCam < lowY) lowY = hy + g_deckCam;
            }
            const float zMin = g_zoomMin < g_zoomMax ? g_zoomMin : g_zoomMax;
            float zt = g_zoomMax, ct = 0.f;
            if (minX < 1e8f) {
                float needX = ((maxX - minX) * 0.5f + 190.f) / 320.f;          // 190 units margin each side
                float needY = (maxY + 170.f + (g_noFloor ? kDeckHead : 0.f)) / (240.f * (0.85f - kGroundNdc)); // hero top below the timer
                if (g_rise) {   // (as seen from where the view is going, so the two never chase each other; out only while that still lets it rise)
                    const float up = RiseWant(baseY);
                    needY = (std::min)((topY + 170.f + (g_noFloor ? kDeckHead : 0.f) - up) / (240.f * (0.85f - kGroundNdc)), (std::max)(0.f, g_zoomMax - up / kViewTop));
                }
                zt = needX > needY ? needX : needY;
                if (zt < zMin) zt = zMin;
                if (zt > g_zoomMax) zt = g_zoomMax;
                ct = (minX + maxX) * 0.5f;
            }
            float lim = g_panHalf > 0.f ? (g_panHalf > 320.f * zt ? g_panHalf - 320.f * zt : 0.f) : 320.f * g_zoomMax - 320.f * zt;   // the view stays inside the widest view (panning: inside the stage)
            const float pc = g_panHalf > 0.f ? g_panC : 0.f;   // (panning: around the stage's centre)
            if (ct < pc - lim) ct = pc - lim;
            if (ct > pc + lim) ct = pc + lim;
            // (item 37, 2026-12-17) Small back-and-forth of the targets (hit shake, a hyper's flicker, a K.O.'d hero
            // bouncing) no longer reaches the view: each target only moves by what goes past a small band around it
            // (zoom 0.03, pan 8 units - well inside the framing's margins), so a steady move passes on unchanged
            // and an oscillation inside the band is dropped.
            {
                static float zHeld = 0.f, cHeld = 0.f;
                static unsigned heldTick = 0;
                if (heldTick + 30 < camTick) { zHeld = zt; cHeld = ct; }   // (a new fight / a gap: start from the target)
                heldTick = camTick;
                constexpr float zb = 0.03f, cb = 8.f;
                if (zt > zHeld + zb) zHeld = zt - zb; else if (zt < zHeld - zb) zHeld = zt + zb;
                if (ct > cHeld + cb) cHeld = ct - cb; else if (ct < cHeld - cb) cHeld = ct + cb;
                zt = zHeld < zMin ? zMin : zHeld > g_zoomMax ? g_zoomMax : zHeld;
                ct = cHeld < pc - lim ? pc - lim : cHeld > pc + lim ? pc + lim : cHeld;
            }
            // Jitter probe (future-work item 37, TheSplitScreenGuy 2026-12-10: the camera jitters during K.O.s / hypers): the
            // zoom / pan target turning back and forth within a few ticks is logged with what drove it.
            {
                static float lastZt = 0.f, lastCt = 0.f, dz1 = 0.f, dc1 = 0.f;
                static unsigned flips = 0, tick = 0, logged = 0;
                ++tick;
                float dz = zt - lastZt, dc = ct - lastCt;
                bool flip = (dz * dz1 < 0.f && fabsf(dz) > 0.02f) || (dc * dc1 < 0.f && fabsf(dc) > 8.f);
                flips = flip ? flips + 1 : (flips > 0 ? flips - 1 : 0);
                if (flips >= 3 && logged < 60) {
                    logged++;
                    char buf[512];
                    int n = snprintf(buf, sizeof(buf), "camjitter t%u ph%u frz%02X zt %.3f (%+.3f) ct %.1f (%+.1f) zoom %.3f camX %.1f |",
                                     tick, Read<uint8_t>(st + 0x324E0), Read<uint8_t>(st + 0x324E6), zt, dz, ct, dc, g_zoom, g_camX);
                    for (int i = 0; i < 6 && n < int(sizeof(buf)) - 40; i++) {
                        uintptr_t r = Rec(st, i);
                        if (!Read<uint8_t>(r)) continue;
                        n += snprintf(buf + n, sizeof(buf) - n, " %d:%02X %.0f,%.0f hp%u a%02X f%02X", i, Read<uint8_t>(r + 1),
                                      Read<float>(r + 0x50), Read<float>(r + 0x54), Read<uint16_t>(r + game::kCharHealth),
                                      Read<uint8_t>(r + 0x280), Read<uint8_t>(r + 0x310));
                    }
                    Log("%s", buf);
                }
                if (fabsf(dz) > 1e-4f) dz1 = dz;
                if (fabsf(dc) > 0.01f) dc1 = dc;
                lastZt = zt; lastCt = ct;
            }
            g_zoom += (zt - g_zoom) * (zt > g_zoom ? 0.08f : 0.025f);   // out fast, in slowly
            float clim = g_panHalf > 0.f ? (g_panHalf > 320.f * g_zoom ? g_panHalf - 320.f * g_zoom : 0.f) : 320.f * g_zoomMax - 320.f * g_zoom;
            g_camX += (ct - g_camX) * 0.06f;
            if (g_camX < pc - clim) g_camX = pc - clim;
            if (g_camX > pc + clim) g_camX = pc + clim;
            const float cap = g_rise ? kViewTop * (g_zoomMax - g_zoom) : 1e9f;
            const float dl = g_rise ? (std::min)(RiseWant(baseY), cap) : DeckLift(lowY);
            g_deckCam += (dl - g_deckCam) * (dl < g_deckCam ? 0.12f : 0.04f);   // down fast, up slowly
            if (g_rise) {
                if (g_deckCam > cap) g_deckCam = (std::max)(0.f, cap);
                static float said = 0.f; static int says = 0;
                if (std::fabs(dl - g_deckCam) < 4.f && std::fabs(g_deckCam - said) > 90.f && says < 200) { says++; said = g_deckCam; Log("clash: the view is %.0f up (lowest floor %.0f, zoom %.2f)", g_deckCam, baseY, g_zoom); }
            }
            g_shiftY = GroundShift(g_zoom, g_camY);
            x = g_camX;
            // The game clamps heroes to camera x -/+ *g_clampHalf: widened by the pan so it never cuts into
            // the fixed arena (KeepInView holds the arena). Sound pan follows the zoom.
            if (g_clampHalf) *g_clampHalf = g_panHalf > 0.f ? g_arenaHalf : g_arenaHalf + (g_camX < 0.f ? -g_camX : g_camX);
            if (g_panDiv) *g_panDiv = 5.f * g_zoom;
        }
        F(0x6914) = F(0x6A18) = F(0x69B4) = x;
        F(0x695C) = F(0x6A24) = F(0x69C0) = x;
        float zEdge = g_dynCam ? g_zoomMax : g_zoom;   // projectiles live in the whole arena, not the zoomed view
        if (g_camY != 9999.f) {
            const float cy = g_camY + Fall().cam + g_deckCam;
            F(0x6918) = F(0x6A1C) = F(0x69B8) = cy;
            F(0x6960) = F(0x6A28) = F(0x69C4) = cy;
            float hh = 240.f * (zEdge > 1.f ? zEdge : 1.f);   // vertical screen edges (projectiles)
            F(0x6998) = cy + hh;
            F(0x699C) = cy - hh;
        }
        float hw = *reinterpret_cast<float*>(kHalfWidth);
        float cx = g_dynCam ? 0.f : x;
        lo = x - hw; hi = x + hw;
        if (zEdge > 1.001f) {
            // Zoomed out: the arena is what the 3x screen shows (centre -/+ 320 x zoom - 80), within the stage
            // walls (S+0x69A0 / 69A4).
            float view = 320.f * zEdge - 80.f;
            lo = cx - view; hi = cx + view;
            if (lo < F(0x69A0)) lo = F(0x69A0);
            if (hi > F(0x69A4)) hi = F(0x69A4);
            // Hero Clash: the screen edges projectiles / beams use = what the zoomed view shows (camera x -/+
            // 320 x zoom), consistent with g_halfView (move code computing edge +/- half width = centre).
            // (Fighters are held by the arena: g_clampHalf / KeepInView.)
            if (g_dynCam) {
                float hv = 320.f * (g_zoom > 1.f ? g_zoom : 1.f);
                lo = x - hv; hi = x + hv;
                if (g_halfView) *g_halfView = hv;
                if (g_halfViewD) *g_halfViewD = hv;
            }
        }
        F(0x6990) = lo;
        F(0x6994) = hi;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Draw-time zoom-out (E4b): after the game recorded its frame (command buffer app+0xDBD08, count +0xDBD2C,
// entries {kind, size, count, tex, p6, p7, data}), shrink the picture around the screen centre by 1/g_zoom:
// - kind 4 size 0x80 with m[0] != 1 = the 3D stage camera (projection + view, P00 2.539 / P11 3.385):
//   P00 and P11 scaled, so the 3D stage zooms out;
// - kind 0x4000 with a sprite-tile texture (low 16 bits 0x10..0x1FF; heroes, effects) = 2D quads in screen
//   units: vertex x / y scaled. The HUD (other textures, its own flat projection) is left alone.
// Runs on the draw thread (simul draw filter) right before the frame's commands are drawn; a frame that is
// drawn more than once is only scaled the first time (the stage projection shows whether it already is).
unsigned g_zoomMask = 7;   // debug: 1 stage projection, 2 flat model matrices, 4 sprite tiles ("zoommask n")
bool g_panel = false;      // Hero Clash: world moved up, old HUD hidden (but the timer), own panel at the bottom
float g_sprYK = 1.f;       // sprite y units per NDC (debug "sprk <percent>")
// Stage-only frames for the stage selector's thumbnails (stagecap.ps1, TheSplitScreenGuy 2026-11-24: no fighters / HUD in
// them): while the file stage_only.flag sits next to the DLL in a Party Edition session, every draw except the
// stage itself is collapsed - phase 1 (health bars), the phase-2 shadow quads (C67
// round shadows) and everything from the sprite block on (heroes, effects, HUD, the mod's overlays).
// The mod's sprite shadows are switched to the game's round ones meanwhile (those are hidden here).
volatile bool g_stageOnly = false;
void StageOnlyFrame() {
    __try {
        uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
        if (!app) return;
        auto* p = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        int phase = 0;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            uint32_t kind = h[0], size = h[1], count = h[2], tex = h[3] & 0xFFFF;
            if (kind == 4 && size == 0x80) {
                const float* d = reinterpret_cast<const float*>(p + 0x18);
                bool flat = d[0] > 0.99f && d[0] < 1.01f;
                if (flat) phase = phase == 0 ? 1 : phase == 2 ? 3 : phase;
                else if (phase == 1) phase = 2;
                else if (phase >= 3) phase = 4;
            } else if ((kind >= 0x2000 && kind <= 0x2003) || kind == 0x4000) {
                bool drop = phase == 1 || phase >= 3 ||
                            (phase == 2 && kind >= 0x2002 && tex == 0xC67);
                if (drop && count && size % count == 0) {
                    uint32_t stride = size / count;
                    for (uint32_t v = 0; v < count; v++) {
                        auto* f = reinterpret_cast<float*>(p + 0x18 + v * stride);
                        f[0] = f[1] = f[2] = 0.f;
                    }
                }
            }
            p += size + 0x18;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
void ZoomFrame();
void PollStageOnly() {   // game thread, every 30 frames
    if (g_frame % 30 || !input::DevKeys()) return;   // (a test tool)
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(g_self, path, MAX_PATH);
    std::wstring f = path;
    f = f.substr(0, f.find_last_of(L"\\/")) + L"\\stage_only.flag";
    bool on = g_mode == Mode::Party && !Online() && GetFileAttributesW(f.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (on == g_stageOnly) return;
    static int savedStyle = -1;
    if (on) {
        savedStyle = shadow::Style();
        shadow::SetStyle(0);
        bool ok = simul::SetDrawFilter(&ZoomFrame);
        Log("stage-only frames ON (thumbnail capture; draw filter %s)", ok ? "set" : "NOT set");
    } else {
        if (savedStyle >= 0) shadow::SetStyle(savedStyle);
        Log("stage-only frames off");
    }
    g_stageOnly = on;
}
void ZoomFrame() {
    // fighter shaders: sprites are drawn 1/zoom as big, so the lighting's texel size follows (shaderfx)
    shaderfx::SetSpriteZoom(!g_stageOnly && g_zoom > 1.001f && ClashView() ? g_zoom : 1.f);
    atmos::SetZoom(!g_stageOnly && g_zoom > 1.001f && ClashView() ? g_zoom : 1.f);   // world-placed haze / embers
    if (g_stageOnly) { StageOnlyFrame(); if (!ClashView()) return; }   // (Hero Clash: zoomed too - glaciertest -ProbeAt gap shots)
    if (g_zoom <= 1.001f || !ClashView()) return;
    const float s = 1.f / g_zoom;
    __try {
        uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
        if (!app) return;
        auto* p = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        // A frame can be drawn more than once: if the first stage projection's P00 is already below the
        // game's 2.539, this buffer is zoomed (checked before anything is changed, below).
        bool checkedFirst = false;
        // Frame order (Versus dumps 2026-11-21), in phases:
        //  0 stage: 3D projections (P00 2.539, view = stage camera) -> zoom;
        //  1 first flat block (P00 ~1): the six health bars (C90 frames, FFFF fills, C9A..C9F portraits,
        //    kind-7 placement) -> leave;
        //  2 3D again (stage camera view): stage extras / animations, shadows (0x2003 C67), particles -> zoom;
        //    (C10 / C12 too: the Clock Tower's see-through scenery); done per projection entry at its first
        //    draw;
        //  3 second flat block: sprite tiles (kind 0x4000: heroes 0x10..0x3FF, effects e.g. 0x49x palette 1A,
        //    0x7xx palette 32) -> zoom; HUD quads C90 / C91 (timer ring + digits, level-gauge icons; kind-7
        //    placement) and the "NEW HERO" text (texture 0) -> leave;
        //  4 3D after the sprites (close camera view): hit sparks, dash / jump dust, other effects -> zoom.
        int phase = 0;
        float* proj = nullptr;    // phase 2: pending projection entry
        float* model = nullptr;   // phase 3: pending kind-7 placement
        auto quadW = [](const uint8_t* e) {
            auto* hh = reinterpret_cast<const uint32_t*>(e);
            float lo = 1e9f, hi = -1e9f;
            const uint32_t stride = hh[1] / hh[2];
            for (uint32_t v = 0; v < hh[2]; v++) { const float x = reinterpret_cast<const float*>(e + 0x18 + v * stride)[0]; lo = (std::min)(lo, x); hi = (std::max)(hi, x); }
            return hi - lo;
        };
        float clearW = 0.f;       // the frame's clear quad (its first command, whatever its texture number): how wide
        if (n > 0) { auto* h0 = reinterpret_cast<const uint32_t*>(p); if (h0[0] == 0x4000 && h0[2] == 4 && h0[1] % 4 == 0) clearW = quadW(p); }
        // Hero Clash panel layout (g_panel): the world is also moved up by g_shiftY (NDC; ndc_y = -P11 y / z -
        // m[9], so m[9] -= shift; sprites are in NDC-like units, y += shift x g_sprYK) and the game's HUD is
        // hidden except the timer (a hidden draw gets all its vertices collapsed to one point).
        const float dy = g_panel ? g_shiftY : 0.f;
        auto scaleProj = [s, dy](float* m) { m[0] *= s; m[5] *= s; m[9] = m[9] * s - dy; };
        auto hide = [](uint8_t* e) {
            auto* hh = reinterpret_cast<uint32_t*>(e);
            if (!hh[2] || hh[1] % hh[2]) return;
            uint32_t stride = hh[1] / hh[2];
            for (uint32_t v = 0; v < hh[2]; v++) {
                auto* f = reinterpret_cast<float*>(e + 0x18 + v * stride);
                f[0] = f[1] = f[2] = 0.f;
            }
        };
        // Round-end tally (team phase 8, only when 1P's side wins: WINS / MAX COMBO / PLAY TIME, letters C94 / C95 in phase 1): hidden
        // with the rest of the old HUD, the results screen has its own table (e171). C94 is otherwise the hyper cut-in, kept below.
        const uintptr_t tst = Read<uintptr_t>(game::kStatePtr);
        const bool tally = tst && Read<uint8_t>(tst + 0x324E0) == 8;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            uint32_t kind = h[0], size = h[1], count = h[2], tex = h[3] & 0xFFFF;
            auto* d = reinterpret_cast<float*>(p + 0x18);
            if (kind == 4 && size == 0x80) {
                bool flat = d[0] > 0.99f && d[0] < 1.01f;   // not exactly 1.0 in the game's matrices
                proj = nullptr;
                model = nullptr;
                if (flat) phase = phase == 0 ? 1 : phase == 2 ? 3 : phase;
                else if (phase == 0) {   // stage (P00 / P11 / m[9] 0.41)
                    if (!checkedFirst) {
                        checkedFirst = true;
                        if (d[0] < 2.5f) return;   // already zoomed (drawn a second time)
                    }
                    if (g_zoomMask & 1) scaleProj(d);
                }
                else if (phase >= 3) {
                    // 3D after the sprite block (own close camera view (0, -43, -81)): hit sparks (C5C), dash /
                    // super-jump dust (untextured particles), C61 / C5E effects, the "<2P" marker -> zoom all.
                    phase = 4;
                    if (g_zoomMask & 2) scaleProj(d);
                }
                else { phase = 2; proj = (g_zoomMask & 2) ? d : nullptr; }
            } else if (kind == 7 && size == 0x40) {
                model = phase == 3 ? d : nullptr;
            } else if (kind >= 0x2000 && kind <= 0x2003) {
                if (g_panel) {
                    // Old HUD: health bars / portraits (phase 1), level gauges (phase 3 C90 / C91 below the
                    // timer: model y < 90; the timer ring + digits sit at y ~101..104).
                    // Not the hyper cut-in (TheSplitScreenGuy 2026-12-04: the character art that flashes up at a hyper's start was
                    // missing in Hero Clash): tex C94, 41 pieces under their own kind-7 matrices in the same flat
                    // block as the health bars (C90 / C91 / C99 / C9A..C9F / CA0..CA5 / untextured fills).
                    // Nor the timer (C91): on a black screen (Raging Demon) the game draws no stage and no sprites, so
                    // the timer comes in phase 1 there (frame dump 2026-12-26; in every other frame phase 1 has no C91).
                    if (phase == 1 && (tex != 0xC94 || tally) && tex != 0xC91) hide(p);
                    else if (phase >= 3 && (tex == 0xC90 || tex == 0xC91) && !(model && model[13] > 90.f) &&
                             !(reinterpret_cast<float*>(p + 0x18)[1] > 90.f)) hide(p);
                    else if (phase == 4 && tex == 0xC67) hide(p);   // the "<2P" point marker
                }
                if (proj) {
                    // World effects / stage extras are kind 0x2000 / 0x2001; the heroes' shadows are 0x2003
                    // with texture C67 (placed on the ground at each hero's x); everything else (stage animations
                    // 0x2002 C11 / C18, shadows C67, particles) is in the world (8-frame dump, 2026-11-21).
                    // (2026-12-17: C10 / C12 are NOT the timer but the Clock Tower's see-through scenery - castle, dome,
                    scaleProj(proj);
                    proj = nullptr;
                }
                model = nullptr;
            } else if ((g_zoomMask & 4) && kind == 0x4000 && tex >= 0x10 && tex < 0xF80 && count && size % count == 0) {
                // (0xF80+ = the mod's own textures: panel card art, assist arrows, select overlays)
                uint32_t stride = size / count;
                for (uint32_t v = 0; v < count; v++) {
                    auto* f = reinterpret_cast<float*>(p + 0x18 + v * stride);
                    f[0] *= s;
                    f[1] = f[1] * s + dy * g_sprYK;
                }
            } else if (g_panel && kind == 0x4000 && tex == 0 && phase >= 3) {
                hide(p);   // "NEW HERO" text
            } else if (g_panel && phase == 1 && kind == 0x4000 && tex == 0 && count && size % count == 0) {
                // The same text on an all black or white picture (Raging Demon, the K.O. flash): no stage and no sprites there, so it
                // comes in phase 1. The picture itself is such a quad too: only what is less than half as wide as the clear quad goes.
                const float w = quadW(p);
                static int logged = 0;
                if (i > 0 && logged < 12) { logged++; Log("clash: untextured quads in phase %d, command %d of %d: %u points, %.3f wide (clear quad %.3f)", phase, i, n, count, w, clearW); }
                if (i > 0 && clearW > 0.f && w < clearW * 0.5f) hide(p);
            }
            p += size + 0x18;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
void Poke(unsigned i, unsigned off, unsigned v) {
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (st) *reinterpret_cast<uint8_t*>(Rec(st, i) + off) = static_cast<uint8_t>(v);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// "Fighting": team table phase (S+0x324E0) >= 4 and both points in their fight state (u8 +0x04 == 1).
bool Fighting() {
    __try {
        uintptr_t st = InMatch() ? Read<uintptr_t>(game::kStatePtr) : 0;
        return st && Read<uint8_t>(st + 0x324E0) >= 4 && Read<uint8_t>(Rec(st, 0) + 4) == 1 &&
               Read<uint8_t>(Rec(st, 1) + 4) == 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void IntroTrace() {
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        auto* a = reinterpret_cast<uint8_t*>(Rec(st, 0));
        auto* c = reinterpret_cast<uint8_t*>(Rec(st, 1));
        uint8_t* mode = Read<uint8_t*>(game::kModePtr);
        Log("clash intro f%llu: phase %d mode %02X-%02X-%02X-%02X-%02X | p1 on%d st%d/%d/%d/%d s280 %02X hp %d vis %d | p2 on%d st%d/%d/%d/%d s280 %02X hp %d vis %d | tm on %d%d%d%d",
            (unsigned long long)g_frame, Read<uint8_t>(st + 0x324E0), mode ? mode[0] : 0xEE, mode ? mode[1] : 0xEE,
            mode ? mode[2] : 0xEE, mode ? mode[3] : 0xEE, mode ? mode[4] : 0xEE,
            a[0], a[4], a[5], a[6], a[7], a[0x280], Read<uint16_t>(Rec(st, 0) + game::kCharHealth), a[0x170],
            c[0], c[4], c[5], c[6], c[7], c[0x280], Read<uint16_t>(Rec(st, 1) + game::kCharHealth), c[0x170],
            Read<uint8_t>(Rec(st, 2)), Read<uint8_t>(Rec(st, 3)), Read<uint8_t>(Rec(st, 4)), Read<uint8_t>(Rec(st, 5)));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Hero Clash camera (TheSplitScreenGuy 2026-11-21): whole stage in view (3x zoom-out at draw time), camera fixed at the
// stage centre facing straight ahead (no pivot towards the fighters), raised so the stage's bottom edge
// sits at the screen's bottom edge. Debug commands zoom / camx / camy still override it.
// Height 60 (TheSplitScreenGuy 2026-11-22: not looking down on the match, feet right at the panel's top edge): a low
// camera shows the stage nearly side-on; the world shift -0.24 puts the ground (y 0) just above the panel
// (ground NDC ~ -0.00139 x height - 0.137 + shift at 3x zoom). Earlier 430 / +0.5 looked down on the floor.
// Height 160 (TheSplitScreenGuy 2026-11-22, later): a little higher so the view looks down at the ground a tiny bit.
constexpr float kClashZoom = kZoomMax, kClashCamY = 160.f;
// The custom stage's camera limits (stage.json maxWidth / stageWidth): at the fight's start from the stage list, then
// (CamLock, twice a second) from the applied stage, so a stage loaded mid-fight (editor "Load in match", user
// 2026-12-09) or a saved Max width / Stage width takes effect at once.
float g_limMw = -1.f, g_limSw = -1.f, g_limNw = -1.f;
void StageLimits(bool start) {
    bool rise = false;
    float mw = 0.f, sw = 0.f, sc = 0.f, nw = 0.f;   // (0 = no limit / no panning / centred on x 0 / the usual closest view)
    if (start || !customstage::LiveLimits(&mw, &sw, &sc, &nw, &rise)) { rise = customstage::MatchCameraRise(); mw = customstage::MatchMaxWidth(); nw = customstage::MatchMinWidth(); sw = customstage::MatchStageWidth(); sc = customstage::MatchStageCenter(); }
    if (rise != g_rise) Log("clash: the camera %s", rise ? "rises with the fighters (cameraRise)" : "stays on the ground");
    g_rise = rise;
    if (!start && mw == g_limMw && sw == g_limSw && sc == g_panC && nw == g_limNw) return;
    g_limMw = mw; g_limSw = sw; g_limNw = nw;
    g_zoomMin = nw > 640.f * kZoomMin ? nw / 640.f : kZoomMin;
    g_zoomMax = mw < 640.f ? kZoomMax : mw < 640.f * kZoomWide ? mw / 640.f : kZoomWide;
    g_panHalf = sw > 640.f * g_zoomMax + 1.f ? sw * 0.5f : 0.f;
    g_panC = sc;
    if (start) return;
    __try {   // the arena as CameraOn sets it, for the new widest view
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        float wall = st ? Read<float>(st + 0x69A4) : 0.f;
        if (g_clampHalf && wall > 320.f && wall < 10000.f) *g_clampHalf = g_arenaHalf = ArenaHalf(g_zoomMax, wall);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    Log("clash: stage limits changed mid-fight: widest zoom %.2f, closest %.2f, arena +-%.0f%s", g_zoomMax, g_zoomMin, g_arenaHalf,
        g_panHalf > 0.f ? ", the camera pans over the stage width" : "");
}
void CameraOn() {
    if (!g_callsPatched) return;   // the camera hook comes with the fighter hooks
    StageLimits(true);
    g_zoom = g_zoomMax;
    g_camLock = 0;
    g_camY = kClashCamY;
    g_shiftY = GroundShift(g_zoom, kClashCamY);
    g_dynCam = true;
    g_camX = 0.f;
    g_deckCam = 0.f;
    if (g_spawnN) g_camX = g_startMid;   // the middle of the starting places
    if (g_panHalf > 0.f) {   // (a shifted stage: start inside its travel, nearest x 0 where the fighters stand)
        float clim = g_panHalf > 320.f * g_zoom ? g_panHalf - 320.f * g_zoom : 0.f;
        if (g_camX < g_panC - clim) g_camX = g_panC - clim;
        if (g_camX > g_panC + clim) g_camX = g_panC + clim;
    }
    for (int i = 0; i < 6; i++) { g_face[i] = 0; g_faceStick[i] = 0; g_faceForce[i] = 0; g_faceUntil[i] = 0; }
    // Own meter per hero, starting from its team's current meter.
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (st) {
            for (int i = 0; i < 6; i++) {
                g_meter[i].gauge = Read<uint16_t>(st + 0x32556 + (i & 1) * 2);
                g_meter[i].lv = Read<uint8_t>(st + 0x3255A + (i & 1));
            }
            MeterPoint(st);
            g_meterOn = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    g_panel = true;
    g_ffa = true;   // everybody hits everybody, nearest hero is the target
    SetOppStores(true);   // the game no longer resets the targets to the other team's point
    // Fighters may use the whole stage: the edge checks' half width = stage half width (walls S+0x69A4).
    // Back to 320 when the fight is left (Poll).
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        float wall = st ? Read<float>(st + 0x69A4) : 0.f;
        // What the zoomed screen shows around the centre, minus 80 so a hero at the limit is fully visible
        // (at 320 x zoom heroes were half outside the frame - TheSplitScreenGuy: "Cable got hit offscreen").
        if (g_clampHalf && wall > 320.f && wall < 10000.f) *g_clampHalf = g_arenaHalf = ArenaHalf(g_zoom, wall);
        if (g_panDiv) *g_panDiv = 5.f * g_zoom;   // sound pan follows the zoomed view
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    bool ok = simul::SetDrawFilter(&ZoomFrame);
    Log("clash: camera on (zoom %.2f, closest %.2f%s, centre, height %.0f, arena +-%.0f%s, draw filter %s)", g_zoom, g_zoomMin,
        g_zoomMax != kZoomMax ? " - the stage's maxWidth" : "", g_camY, g_arenaHalf,
        g_panHalf > 0.f ? " around the camera, which pans over the stage's stageWidth" : "", ok ? "on" : "NOT installed");
    if (g_panHalf > 0.f) {
        float wall = 0.f;
        __try { uintptr_t st = Read<uintptr_t>(game::kStatePtr); wall = st ? Read<float>(st + 0x69A4) : 0.f; } __except (EXCEPTION_EXECUTE_HANDLER) {}
        Log("clash: panning stage: half width %.0f (the base stage's walls +-%.0f)", g_panHalf, wall);
    }
}
// Bottom panel (TheSplitScreenGuy design 2026-11-21): the lower 25% of the frame (NDC y -0.5 .. -1) holds one card per
// player in the player's colour: "nP" tag, hero name, health left in % (record +0x578, full 144) and the
// team's hyper-meter level (S+0x3255A + side, found by live diff; one meter per team in MvC2). Drawn on the
// game thread after the frame is recorded (OnRender), as overlay quads (untextured, so the zoom leaves them).
constexpr float kPanelTop = -0.5f;
// Card art (TheSplitScreenGuy 2026-11-22): the hero's victory portrait (artrep::WinnerRgba: skin art or the game's,
// 256x256 RGBA rows bottom-up) over a dark version of the player colour, composed on the CPU into texture
// 0xFE8 + player. Health lost darkens the art from the top down (fully dark at KO); rebuilt only when the
// health changes. At <= 10% the card flashes red (vertex colour of the quad).
constexpr uint32_t kCardArtTex = 0xFE8;
constexpr int kCardArtDrop = 10;   // portrait shift down inside the card (texels of 256; ~1.8 screen px each at 1080p)
struct CardArt {
    int ch = -1;                    // character the portrait belongs to
    std::vector<uint32_t> art;      // portrait, empty = none
    int shownHp = -1;               // health the texture was built for
    uint32_t shownCol = 0;          // card colour it was built with (Team Play colours change from the editor)
    gfx::Image img;                 // the card as built (the boss's crystal is painted on it)
    uint32_t serial = 0;            // counts the builds
};
CardArt g_cardArt[6];
// Card background pattern per player (TheSplitScreenGuy 2026-11-24: each player their own design, P1 keeps the stripes);
// true = this texel gets the light (+5%) part of the pattern. x / ty: texel, ty from the top; the glow
// centre is (128, 118).
bool CardPattern(int pl, int x, int ty) {
    const int dx = x - 128, dy = ty - 118;
    switch (pl) {
    default:
    case 0: return ((x - ty + 1024) % 18) < 7;                          // P1: diagonal stripes
    case 1: {                                                            // P2: halftone dots
        int cx = x % 14 - 7, cy = ty % 14 - 7;
        return cx * cx + cy * cy < 22;
    }
    case 2: {                                                            // P3: zigzag chevrons
        int zig = (x % 24 < 12) ? x % 12 : 11 - x % 12;
        return ((ty + zig + 1024) % 16) < 6;
    }
    case 3: {                                                            // P4: diamond lattice (thin lines)
        int a = (x + ty) % 22, b = (x - ty + 1024) % 22;
        return a < 3 || b < 3;
    }
    case 4: {                                                            // P5: rings around the glow
        int d = static_cast<int>(sqrtf(float(dx * dx + dy * dy)));
        return d % 16 < 6;
    }
    case 5: {                                                            // P6: sunburst rays from the glow
        float ang = atan2f(float(dy), float(dx));                        // -pi..pi
        int ray = static_cast<int>((ang + 3.14159265f) * 24.f / 3.14159265f);   // 48 wedges
        return (ray & 1) == 0;
    }
    }
}
void BuildCardArt(int pl, int hp, uint32_t col) {
    CardArt& c = g_cardArt[pl];
    gfx::Image img;
    img.width = img.height = 256;
    img.px.resize(256 * 256);
    const float cr = float((col >> 16) & 0xFF), cg = float((col >> 8) & 0xFF), cb = float(col & 0xFF);
    int darkRows = hp <= 0 ? 256 : 256 - (hp * 256 + 143) / 144;  // from the top
    for (int y = 0; y < 256; y++) {
        const int ty = 255 - y;             // rows are stored bottom-up; ty = row from the top
        bool dark = ty < darkRows;
        for (int x = 0; x < 256; x++) {
            // Card background (2026-11-23): diagonal gradient in the player colour (lighter top-left, darker
            // bottom-right), a soft glow behind the hero (tinted towards white in the middle), fine diagonal
            // stripes and a thin light rim.
            float bri = 0.46f - 0.30f * float(x + ty) / 510.f, white = 0.f;
            float dx = float(x - 128), dy = float(ty - 118);
            float glow = 1.f - sqrtf(dx * dx + dy * dy) / 175.f;
            if (glow > 0.f) { glow *= glow; bri += 0.34f * glow; white = 0.16f * glow; }
            if (CardPattern(pl, x, ty)) bri += 0.05f;
            bool rim = x < 2 || x > 253 || ty < 2 || ty > 253;
            if (rim) { bri = 0.85f; white = 0.25f; }
            else if (x < 6 || x > 249 || ty < 6 || ty > 249) bri *= 0.7f;   // dark line inside the rim
            auto ch = [&](float c) {
                float v = c * bri * (1.f - white) + 255.f * white;
                return uint32_t(v < 0.f ? 0.f : v > 255.f ? 255.f : v);
            };
            uint32_t r = ch(cr), g = ch(cg), b = ch(cb);
            // Portrait moved down by kCardArtDrop texels (TheSplitScreenGuy 2026-11-24: heads were cut off by the meter
            // bar on the card's top edge); rows are bottom-up, so output row y shows art row y + drop.
            if (!c.art.empty() && y + kCardArtDrop < 256) {
                uint32_t s = c.art[(y + kCardArtDrop) * 256 + x];
                uint32_t a = s >> 24, sr = s & 0xFF, sg = (s >> 8) & 0xFF, sb = (s >> 16) & 0xFF;
                r = (sr * a + r * (255 - a)) / 255;
                g = (sg * a + g * (255 - a)) / 255;
                b = (sb * a + b * (255 - a)) / 255;
            }
            if (rim) { r = ch(cr); g = ch(cg); b = ch(cb); }   // the rim stays on top of the art
            if (dark) { r = r * 22 / 100; g = g * 22 / 100; b = b * 22 / 100; }
            img.px[y * 256 + x] = 0xFF000000u | (b << 16) | (g << 8) | r;
        }
    }
    void* obj = gfx::EngineTexture(kCardArtTex + pl);
    if (!obj) obj = gfx::CreateTexture(kCardArtTex + pl, 256, 256);
    if (obj && gfx::Write(obj, img)) c.shownHp = hp;
    if (pl == selgame::kBossRec && selgame::BossClash()) { c.img = std::move(img); c.serial++; }
}
// Team Play arrows (TheSplitScreenGuy 2026-12-10): over every standing hero a down arrow in its team's colour (team 1 = 1P's,
// team 2 = 2P's) carrying the player number, so teammates are easy to find. World -> NDC as the Hero Clash view
// draws it (ZoomFrame): 320 x / 240 y units per NDC unzoomed, unzoomed ground = (y - camera y) / 240 - 0.411,
// everything divided by the zoom and moved up by g_shiftY. Setting: [clash] teamArrows (editor Game settings).
void DrawTeamArrows(uintptr_t st) {
    const float z = g_zoom > 1.001f ? g_zoom : 1.f, shift = z > 1.001f ? g_shiftY : 0.f;
    const float camX = Read<float>(st + 0x6914), camY = Read<float>(st + 0x6918);
    if (!(camX > -1e5f && camX < 1e5f) || !(camY > -1e5f && camY < 1e5f)) return;
    const float px2ndcX = 1.f / 772.f, px2ndcY = 1.f / 540.f, tpx = 4.f;   // text: 6 x 7 cells of tpx frame pixels
    static float smoothY[6] = {-9.f, -9.f, -9.f, -9.f, -9.f, -9.f};
    for (int pl = 0; pl < 6; pl++) {
        uintptr_t r = Rec(st, pl);
        if (!selgame::ClashSeat(pl) || !Read<uint8_t>(r) || Read<uint16_t>(r + game::kCharHealth) == 0) continue;
        const float wx = Read<float>(r + 0x50), wy = Read<float>(r + 0x54);
        if (!(wx > -1e5f && wx < 1e5f) || !(wy > -1e5f && wy < 1e5f)) continue;
        float ax = (wx - camX) / 320.f / z;
        // Tip 15 px (1080p) over the sprite's top (shadow::SpriteTop, measured on the drawn frame; TheSplitScreenGuy 2026-12-10), eased so
        // the arrow glides as the sprite grows / shrinks frame to frame. No measurement: ~235 units over the feet.
        float top;
        const float target = shadow::SpriteTop(pl, &top) ? top + 15.f * px2ndcY
                                                         : ((wy + 235.f - camY) / 240.f - 0.411f) / z + shift;
        if (smoothY[pl] < -2.f || fabsf(target - smoothY[pl]) > 0.6f) smoothY[pl] = target;   // first frame / a jump (respawn)
        else smoothY[pl] += (target - smoothY[pl]) * 0.18f;
        float ay = smoothY[pl];
        if (ax < -0.95f) ax = -0.95f;
        if (ax > 0.95f) ax = 0.95f;
        if (ay > 0.72f) ay = 0.72f;
        if (ay < kPanelTop + 0.05f) ay = kPanelTop + 0.05f;
        const uint32_t col = selgame::TeamColorArgb(pl & 1);   // (editor: Team colours)
        char tag[8];
        _snprintf_s(tag, _TRUNCATE, "%dP", pl + 1);
        const float tw = strlen(tag) * 6 * tpx * px2ndcX, th = 7 * tpx * px2ndcY;
        const float padX = 6 * px2ndcX, padY = 5 * px2ndcY, o = 2.5f * px2ndcX, oy = 2.5f * px2ndcY;
        const float triH = 0.035f, triW = 0.022f;
        const float bx0 = ax - tw / 2 - padX, bx1 = ax + tw / 2 + padX;
        const float by1 = ay + triH, by0 = by1 + th + 2 * padY;   // box: top by0, bottom by1 (NDC, up = +)
        // outline (black), then the colour
        float to[8] = {ax - triW - o * 1.6f, by1 + oy, ax + triW + o * 1.6f, by1 + oy, ax, ay - 2.2f * oy, ax, ay - 2.2f * oy};
        overlay::Quad4(to, 0xE0000000);
        overlay::Quad(bx0 - o, by0 + oy, bx1 + o, by1 - oy, 0xE0000000);
        float tri[8] = {ax - triW, by1 + 0.001f, ax + triW, by1 + 0.001f, ax, ay, ax, ay};
        overlay::Quad4(tri, col);
        overlay::Quad(bx0, by0, bx1, by1, col);
        overlay::Quad(bx0, by0, bx1, by0 - (by0 - by1) * 0.45f, 0x40FFFFFF);   // a little shine on the top half
        const float tx = ax - tw / 2, ty = by0 - padY;
        selui::Text(tx + 0.6f * tpx * px2ndcX, ty - 0.6f * tpx * px2ndcY, tag, tpx, 0xC0000000);
        selui::Text(tx, ty, tag, tpx, 0xFFFFFFFF);
    }
}
// Boss Clash: the boss's card. A frame round it (the armor's colour = armor on, flashing white when it takes a hit; dull red = broken), and the
// armor as a crystal (crystal.h, TheSplitScreenGuy 2026-12-30): cut into one piece per hyper needed, each
// hyper knocks one out; or it cracks and drains with the damage; broken, its pieces fly back together until it is whole again.
constexpr uint32_t kCrystalTex[3] = {0xFC8, 0xFC9, 0xFDC};   // 64, 128, 256 texels
void BossCrystal(float x0, float y0, float x1, float y1, bool hit, uint32_t tint) {
    const float px = 1.f / 772.f, py = 1.f / 540.f;
    static bool was = true;
    static uint64_t backAt = 0;
    if (g_armor && !was) backAt = g_frame;
    was = g_armor;
    const CardArt& card = g_cardArt[selgame::kBossRec];
    if (!crystal::Ready() || card.img.px.size() != 256 * 256) return;
    const bool byDmg = selgame::BossArmorDmg() > 0;   // (then it runs empty with the damage)
    const int needs = ArmorNeeds(), took = g_armorTook, gone = g_armorFull - g_armorLeft;
    const float left = 1.f - float(took) / float(needs);
    const int wear = left > 0.75f ? 0 : left > 0.5f ? 1 : left > 0.25f ? 2 : 3;
    const bool cut = !byDmg && needs > 1;
    static int lastTook = 0;
    static uint64_t lostAt = 0;
    if (g_armor && took > lastTook) lostAt = g_frame;
    lastTook = g_armor ? took : 0;
    const bool back = backAt && g_frame - backAt < 8;
    crystal::Look l;
    if (g_armor) {
        l.cell = wear;
        l.body = hit || back ? 0xFFFFFFFF : ArmorMix(0, 0.f);
        if (cut) {
            l.cell = 0; l.pieces = needs; l.gone = took; l.empty = true;
            if (took && g_frame - lostAt < 18) l.fly = 1 + int(g_frame - lostAt);
        }
        if (byDmg && took) { l.empty = true; l.from = 36 + int(184.f * (1.f - left)); l.line = ArmorMix(0xFFFFFF, 0.62f); }
    } else if (gone < 4) {
        l.cell = byDmg ? 3 : 0; l.body = 0xFFFFFFFF;
        if (cut) { l.pieces = needs; l.gone = needs - 1; l.empty = true; }
    } else {
        const float k = (std::min)(1.f, float(gone) / float((std::max)(1, g_armorFull)));
        const int i = int(k * 15.999f);
        l.cell = 8 + i; l.empty = true; l.body = ArmorMix(0, 0.38f - 0.38f * float(i * i) / 225.f);
    }
    // The cell: 128 frame px high, the crystal 92 of it
    const float w = 102.9f * px, h = 128.f * py;
    const float cx = x0 + 47 * px, cx0 = cx - w / 2, cy0 = y1 + 146 * py;
    const int size = crystal::Size(), slot = size == 64 ? 0 : size == 128 ? 1 : 2;
    static crystal::Look shown;
    static int shownSize = 0;
    static uint32_t shownCard = 0;
    static float shownAt[4] = {};
    const float at[4] = {x0, y0, x1, h};
    if (!(shown == l) || shownSize != size || shownCard != card.serial || memcmp(at, shownAt, sizeof(at)) != 0) {
        gfx::Image under, img;
        under.width = under.height = 256;
        under.px.resize(256 * 256);
        for (int y = 0; y < 256; y++) {   // the card's own picture there, as the GPU stretches it (rows bottom-up)
            const float v = (cy0 - (255.5f - y) / 256.f * h - y1) / (y0 - y1) * 256.f - 0.5f;
            const int vi = int(floorf(v)), v0 = (std::min)(255, (std::max)(0, vi)), v1 = (std::min)(255, (std::max)(0, vi + 1));
            const float vf = v - vi;
            for (int x = 0; x < 256; x++) {
                const float u = (cx0 + (x + 0.5f) / 256.f * w - x0) / (x1 - x0) * 256.f - 0.5f;
                const int ui = int(floorf(u)), u0 = (std::min)(255, (std::max)(0, ui)), u1 = (std::min)(255, (std::max)(0, ui + 1));
                const float uf = u - ui;
                const uint32_t a = card.img.px[v0 * 256 + u0], b = card.img.px[v0 * 256 + u1], c = card.img.px[v1 * 256 + u0], d = card.img.px[v1 * 256 + u1];
                uint32_t o = 0xFF000000u;
                for (int sh = 0; sh < 24; sh += 8) {
                    const float t = float(a >> sh & 255) * (1 - uf) + float(b >> sh & 255) * uf, e = float(c >> sh & 255) * (1 - uf) + float(d >> sh & 255) * uf;
                    o |= uint32_t(t * (1 - vf) + e * vf + 0.5f) << sh;
                }
                under.px[y * 256 + x] = o;
            }
        }
        crystal::Paint(l, under, size, &img);
        void* obj = gfx::EngineTexture(kCrystalTex[slot]);
        if (!obj) obj = gfx::CreateTexture(kCrystalTex[slot], uint32_t(size), uint32_t(size));
        if (!obj || !gfx::Write(obj, img)) return;
        shown = l; shownSize = size; shownCard = card.serial;
        memcpy(shownAt, at, sizeof(at));
    }
    const float in = (std::max)(cx0, x0), u0 = (in - cx0) / w;   // (not over the card's frame)
    overlay::TexQuadUV(in, cy0, cx0 + w, cy0 - h, kCrystalTex[slot], tint, u0, 1.f, 1.f, 0.f);
    if (!g_armor && gone >= 4 && g_armorLeft > 0) {   // seconds until it is back
        char n[8];
        _snprintf_s(n, _TRUNCATE, "%d", (g_armorLeft + 59) / 60);
        const float t = 5.f, tw = (strlen(n) * 6 - 1) * t * px, tx = cx - tw / 2, ty = cy0 - h / 2 + 3.5f * t * py;
        for (const auto& o : {std::pair<float, float>{-2.f, 0.f}, {2.f, 0.f}, {0.f, 2.5f}, {0.f, -2.5f}}) selui::Text(tx + o.first * px, ty + o.second * py, n, t, 0xFF000000);
        selui::Text(tx, ty, n, t, 0xFFFFFFFF);
    }
}
void BossArmorArt(float x0, float y0, float x1, float y1, bool alive, uint32_t tint) {
    const float px = 1.f / 772.f, py = 1.f / 540.f;
    const bool hit = g_armor && g_armorHit && g_frame - g_armorHit < 8;
    const uint32_t fc = !alive ? 0xFF505058 : hit ? 0xFFFFFFFF : g_armor ? ArmorMix(0xFFFFFF, 0.15f) : 0xFFB02828;
    const float f = 5.f;
    overlay::Quad(x0 - f * px, y0 + f * py, x1 + f * px, y0, fc); overlay::Quad(x0 - f * px, y1, x1 + f * px, y1 - f * py, fc);
    overlay::Quad(x0 - f * px, y0, x0, y1, fc); overlay::Quad(x1, y0, x1 + f * px, y1, fc);
    selui::BossMark(x1 - 14 * px, y0 - 0.056f, 3.2f);   // right edge, between the meter and the health number
    if (!alive) return;
    BossCrystal(x0, y0, x1, y1, hit, tint);
    const char* w = g_armor ? "ARMOR" : "BROKEN";
    const uint32_t wc = g_armor ? ArmorMix(0xFFFFFF, 0.55f) : (g_frame / 10) & 1 ? 0xFFFFE060 : 0xFFFF7050;
    selui::Text(x0 + 10 * px, y1 + 30 * py, w, 3.f, 0xFF000000);
    selui::Text(x0 + 8 * px, y1 + 32 * py, w, 3.f, wc);
}
void DrawPanelInner() {
    uintptr_t st = Read<uintptr_t>(game::kStatePtr);
    if (!st) return;
    simul::RestoreOverlayState();
    // The frame's final blend can be additive (hyper effects end the frame with it): the panel then came out
    // see-through, the lava stage's orange glow shining through the cards (TheSplitScreenGuy 2026-11-25). Force the normal
    // alpha blend (PVR blend mode 0x32, as the sprites use).
    { int alphaBlend = 0x32; overlay::RawState(1, &alphaBlend, 4); }
    shaderfx::SetClipBelow(kPanelTop);   // the fighter lighting stays above the panel (it is applied after it)
    overlay::SetZ(0.f);
    if (glassfx::Count()) {   // the boss's broken armor flies over the fight, behind the panel
        const float z = g_zoom > 1.001f ? g_zoom : 1.f;
        glassfx::Draw({Read<float>(st + 0x6914), Read<float>(st + 0x6918), 1.f / (320.f * z), 1.f / (240.f * z), kGroundNdc + 95.f / (240.f * z)});
    }
    overlay::Quad(-1.f, kPanelTop, 1.f, -1.f, 0xF0101018);         // panel background
    overlay::Quad(-1.f, kPanelTop, 1.f, kPanelTop - 0.012f, 0xFF606070);   // top rule
    const float px2ndcX = 1.f / 772.f, px2ndcY = 1.f / 540.f;     // frame pixels -> NDC (as simul's labels)
    // One card per fighter of this match (2..6: players 1..n, selgame::ClashFighters), spread over the width.
    // Cards in order: the fighting records (uneven Team Play has gaps, e.g. 1 vs 2 = records 0, 1, 3).
    const bool boss = selgame::BossClash(), teams = selgame::TeamPlay();
    int order[6], cards = 0, team1 = 0;
    if (boss) { for (int i : {0, 2, 3, 4, 5, selgame::kBossRec}) if (selgame::ClashSeat(i)) order[cards++] = i; team1 = cards - 1; }   // the challengers, then the boss far right
    else if (teams) {   // team 1 (side 0: 1P 3P 5P) first, then team 2
        for (int s = 0; s < 2; s++)
            for (int k = 0; k < 3; k++)
                if (selgame::ClashSeat(s + 2 * k)) { order[cards++] = s + 2 * k; if (s == 0) team1++; }
    } else {
        for (int i = 0; i < 6; i++) if (selgame::ClashSeat(i)) order[cards++] = i;
    }
    if (!cards) return;
    // Cards keep about the 6-card shape (art isn't stretched): at most 0.42 wide, the row centred.
    // Team Play (TheSplitScreenGuy 2026-12-10): team 1 (1P, 3P, 5P) on the left, team 2 (2P, 4P, 6P) on the right, a gap between.
    const float sep = teams || boss ? 0.06f : 0.f;
    // Boss Clash (TheSplitScreenGuy 2026-12-30): the five a little smaller, the boss's card larger, far right.
    const float bossW = boss ? 0.44f : 0.f;
    const float cardW = boss ? (std::min)((2.f - sep - bossW) / team1, 0.38f) : (std::min)((2.f - sep) / cards, 0.42f), gap = 0.012f,
                left = boss ? -(team1 * cardW + sep + bossW) / 2.f : -(cards * cardW + sep) / 2.f;
    for (int slot = 0; slot < cards; slot++) {
        const int pl = order[slot];
        uintptr_t r = Rec(st, pl);   // player pl owns record pl (side = pl & 1, pick slot = pl / 2)
        auto* b = reinterpret_cast<uint8_t*>(r);
        // Team Play: the card takes its team's colour - 1P's for team 1, 2P's for team 2 (TheSplitScreenGuy 2026-12-10)
        uint32_t col = selgame::TeamPlay() ? selgame::TeamColorArgb(pl & 1) : cursor::ColorArgbReal(pl);
        float x0 = left + slot * cardW + ((teams || boss) && slot >= team1 ? sep : 0.f) + gap;
        const bool isBoss = boss && pl == selgame::kBossRec;
        float x1 = x0 + (isBoss ? bossW : cardW) - 2 * gap;
        float y0 = kPanelTop - 0.04f, y1 = -1.f + 0.04f;
        if (isBoss) { y0 += 0.018f; y1 -= 0.022f; }
        else if (boss) { y0 -= 0.012f; y1 += 0.012f; }
        int hp = Read<uint16_t>(r + game::kCharHealth);
        // Card art: the hero's victory portrait, darkened from the top as health is lost.
        CardArt& ca = g_cardArt[pl];
        if (ca.ch != b[1]) {
            ca.ch = b[1];
            ca.art.clear();
            if (!artrep::WinnerRgba(pl, &ca.art) || ca.art.size() != 256 * 256) ca.art.clear();
            ca.shownHp = -1;
        }
        if (ca.shownHp != hp || ca.shownCol != col) { ca.shownCol = col; BuildCardArt(pl, hp, col); }
        bool flash = hp > 0 && hp * 10 <= 144 && ((g_frame / 8) & 1);   // <= 10%: red flash
        if (gfx::EngineTexture(kCardArtTex + pl))
            overlay::TexQuad(x0, y0, x1, y1, kCardArtTex + pl, flash ? 0xFFFF3030 : 0xFFFFFFFF);
        else
            overlay::Quad(x0, y0, x1, y1, (col & 0x00FFFFFF) | 0x50000000);
        // Hyper meter as the coloured strip on top of the card (TheSplitScreenGuy 2026-11-22): 5 segments = levels; full
        // segments for levels reached, the current one filled by the team's gauge (S+0x32556 + side * 2,
        // ~144 per level), the rest dark. MvC2 keeps one meter per team.
        {
            int lv = g_meterOn ? g_meter[pl].lv : Read<uint8_t>(st + 0x3255A + b[2]);
            int gauge = g_meterOn ? g_meter[pl].gauge : Read<uint16_t>(st + 0x32556 + b[2] * 2);
            float part = lv >= 5 ? 0.f : (gauge > 144 ? 1.f : gauge / 144.f);
            // Glossy look (2026-11-23, like MvC2's own hyper gauge): metal frame, recessed dark troughs,
            // each filled segment = a lit tube (light top half, sharp step to a darker bottom half), a white
            // gloss band + bright top line, dark bottom line; the partial segment has a bright leading edge.
            // MAX flashes gold and a shine sweeps across the bar.
            const float pxX = px2ndcX, pxY = px2ndcY;
            const float segGap = 0.008f, segW = (x1 - x0 - 4 * segGap) / 5.f;
            const float by0 = y0 + 0.006f, by1 = y0 - 0.038f, bh = by0 - by1, bmid = by0 - bh * 0.48f;
            auto mix = [](uint32_t a, uint32_t b, float t) {
                auto c = [&](int sh) {
                    float v = ((a >> sh) & 0xFF) * (1.f - t) + ((b >> sh) & 0xFF) * t;
                    return uint32_t(v + 0.5f) << sh;
                };
                return 0xFF000000u | c(16) | c(8) | c(0);
            };
            uint32_t base = (col & 0x00FFFFFF) | 0xFF000000;
            bool gold = lv >= 5 && ((g_frame / 6) & 1);   // MAX: flashes gold
            if (gold) base = 0xFFFFC830;
            const uint32_t hi = mix(base, 0xFFFFFFFF, gold ? 0.6f : 0.55f), lo1 = mix(base, 0xFF000000, 0.25f),
                           lo2 = mix(base, 0xFF000000, 0.68f);
            // Frame: black outline, then a metal rim (light top, dark bottom) the gaps show through.
            overlay::Quad(x0 - 3 * pxX, by0 + 3 * pxY, x1 + 3 * pxX, by1 - 3 * pxY, 0xFF000000);
            overlay::QuadV(x0 - 2 * pxX, by0 + 2 * pxY, x1 + 2 * pxX, by1 - 2 * pxY, 0xFFB8B8C4, 0xFF34343E);
            auto fill = [&](float sx0, float sx1) {
                overlay::QuadV(sx0, by0, sx1, bmid, hi, base);
                overlay::QuadV(sx0, bmid, sx1, by1, lo1, lo2);
                overlay::QuadV(sx0, by0 - 1.5f * pxY, sx1, by0 - bh * 0.40f, 0x90FFFFFF, 0x10FFFFFF);   // gloss
                overlay::Quad(sx0, by0, sx1, by0 - 1.5f * pxY, 0xD0FFFFFF);                              // top line
                overlay::Quad(sx0, by1 + 1.5f * pxY, sx1, by1, 0x90000000);                              // bottom line
            };
            for (int k = 0; k < 5; k++) {
                float sx0 = x0 + k * (segW + segGap), sx1 = sx0 + segW;
                overlay::QuadV(sx0, by0, sx1, by1, 0xFF05050A, 0xFF22222C);   // empty trough
                overlay::Quad(sx0, by0, sx1, by0 - 1.5f * pxY, 0xFF000000);   // inner shadow under the rim
                if (k < lv) fill(sx0, sx1);
                else if (k == lv && part > 0.f) {
                    float fx = sx0 + segW * part;
                    fill(sx0, fx);
                    if (fx - sx0 > 2 * pxX) overlay::Quad(fx - 2 * pxX, by0, fx, by1, 0xC0FFFFFF);   // leading edge
                }
            }
            if (lv >= 5) {   // shine sweep: a slanted white band across the bar every ~1.3 s
                const float span = x1 - x0, w = segW * 0.6f, slant = bh * 0.6f;
                float sx = x0 - w - slant + (span + 2 * w + 2 * slant) * float(g_frame % 80) / 80.f;
                auto cl = [&](float v) { return v < x0 ? x0 : v > x1 ? x1 : v; };
                float p[8] = {cl(sx + slant), by0, cl(sx + slant + w), by0, cl(sx + w), by1, cl(sx), by1};
                if (p[2] > p[0] || p[4] > p[6]) overlay::Quad4(p, 0x60FFFFFF);
            }
        }
        float tx = x0 + 10 * px2ndcX, ty = y0 - 0.056f;
        char tag[8];
        _snprintf_s(tag, _TRUNCATE, "%dP", pl + 1);
        auto shadowText = [&](float x, float y, const char* s, float px, uint32_t c) {
            selui::Text(x + px * 0.6f * px2ndcX, y - px * 0.6f * px2ndcY, s, px, 0xC0000000);
            selui::Text(x, y, s, px, c);
        };
        shadowText(tx, ty, tag, 5.f, 0xFFFFFFFF);
        if (isBoss) BossArmorArt(x0, y0, x1, y1, hp > 0, flash ? 0xFFFF3030 : 0xFFFFFFFF);
        int num, den;
        if (teams && RatioNow() && selgame::HealthRatio(pl & 1, &num, &den)) {   // Ratio: the smaller team's health is worth more
            const char* rt = num % den ? "X1.5" : num / den == 3 ? "X3" : "X2";
            const float rx = tx + 3 * 6 * 5.f * px2ndcX, rw = (strlen(rt) * 6 - 1) * 5.f * px2ndcX;
            overlay::Quad(rx - 9 * px2ndcX, ty + 8 * px2ndcY, rx + rw + 9 * px2ndcX, ty - 43 * px2ndcY, 0xD8100818);   // dark plate: readable over any portrait
            shadowText(rx, ty, rt, 5.f, 0xFFFFD040);
        }
        // Lives (item 21): one pip per life the hero still has (the current one included), right of the tag;
        // spent lives stay as dark pips.
        const int lives = selgame::ClashLives(), livesNow = selgame::ClashLivesLeft(pl) + (hp > 0 ? 1 : 0);
        if (lives > 1) {
            float pw = 28 * px2ndcX, ph = 28 * px2ndcY, pgap = 8 * px2ndcX;
            float lx = tx + 2 * 6 * 5.f * px2ndcX + 16 * px2ndcX, ly = ty - 3 * px2ndcY;
            // 4 or 5 lives (TheSplitScreenGuy 2026-12-17: they ran off the card): shrink the row to the room left of the card's
            // right edge (smaller diamonds, tighter gaps, centred on the same line); 1-3 lives keep today's size.
            if (lives >= 4) {
                const float room = (x1 - 8 * px2ndcX) - lx, need = lives * (pw + pgap) - pgap + 4 * px2ndcX;
                if (need > room && room > 0.f) {
                    const float s = (std::max)(0.45f, room / need);
                    ly -= (ph - ph * s) / 2;
                    pw *= s; ph *= s; pgap *= s;
                }
            }
            for (int k = 0; k < lives; k++) {
                const float cx = lx + k * (pw + pgap) + pw / 2, cy = ly - ph / 2;
                float d[8] = {cx, cy + ph / 2 + 2 * px2ndcY, cx + pw / 2 + 2 * px2ndcX, cy, cx, cy - ph / 2 - 2 * px2ndcY, cx - pw / 2 - 2 * px2ndcX, cy};
                overlay::Quad4(d, 0xE0000000);   // outline
                float e[8] = {cx, cy + ph / 2, cx + pw / 2, cy, cx, cy - ph / 2, cx - pw / 2, cy};
                overlay::Quad4(e, k < livesNow ? (col | 0xFF000000) : 0xFF303038);
                if (k < livesNow) {
                    float g[8] = {cx, cy + ph / 2, cx + pw / 4, cy + ph / 4, cx, cy, cx - pw / 4, cy + ph / 4};
                    overlay::Quad4(g, 0x90FFFFFF);   // a little shine on the top half
                }
            }
        }
        // Health left, bottom right over the art.
        char hs[8];
        if (hp <= 0 && livesNow > 0 && g_koAt[pl]) {   // waiting to come back: seconds to go
            const uint64_t gone = g_frame - g_koAt[pl];
            _snprintf_s(hs, _TRUNCATE, "%d", gone >= 300 ? 0 : int((300 - gone + 59) / 60));
        } else if (hp <= 0) strcpy_s(hs, "KO");
        else _snprintf_s(hs, _TRUNCATE, "%d%%", (hp * 100 + 143) / 144);
        float hw = strlen(hs) * 6 * 8.f * px2ndcX;
        // Smash-style tint (TheSplitScreenGuy 2026-11-24): the number goes white -> yellow -> red -> dark red as health
        // is lost, blended smoothly between those stops.
        uint32_t hcol = 0xFF909090;
        if (hp > 0) {
            static const float stopAt[4] = {0.f, 0.35f, 0.7f, 1.f};   // health lost
            static const uint32_t stopCol[4] = {0xFFFFFFFF, 0xFFFFE030, 0xFFFF3020, 0xFF900A0A};
            float lost = 1.f - (hp > 144 ? 144 : hp) / 144.f;
            int k = 0;
            while (k < 2 && lost > stopAt[k + 1]) k++;
            float t = (lost - stopAt[k]) / (stopAt[k + 1] - stopAt[k]);
            t = t < 0.f ? 0.f : t > 1.f ? 1.f : t;
            uint32_t a = stopCol[k], c = stopCol[k + 1];
            hcol = 0xFF000000;
            for (int sh = 0; sh <= 16; sh += 8)
                hcol |= uint32_t(((a >> sh) & 0xFF) * (1.f - t) + ((c >> sh) & 0xFF) * t + 0.5f) << sh;
        }
        shadowText(x1 - hw - 8 * px2ndcX, y1 + 70 * px2ndcY, hs, 8.f, hcol);
    }
    shadow::SetMeasureTops(teams && selgame::TeamArrows());
    if (teams && selgame::TeamArrows() && !hyperbg::BlackScreenNow()) DrawTeamArrows(st);   // (nobody is drawn on a black screen)
}
void DrawPanel() {
    if (!g_panel || !ClashView()) return;
    __try {
        DrawPanelInner();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Round intro: both points have u32 +0x04 == 0x100 (st 0/1) and the teammates are still off.
bool IntroStart() {
    __try {
        uintptr_t st = InMatch() ? Read<uintptr_t>(game::kStatePtr) : 0;
        // Versus trace (2026-11-21): team phase S+0x324E0 = 2 while the intros play; the points come on
        // (+0x00 = 1, health set) with state bytes +4..+7 = 0/0/1/x; phase 3 = intro done, 4 = FIGHT.
        return st && Read<uint8_t>(st + 0x324E0) == 2 && Read<uint8_t>(Rec(st, 0)) && Read<uint8_t>(Rec(st, 1)) &&
               Read<uint8_t>(Rec(st, 0) + 4) == 0 && Read<uint8_t>(Rec(st, 1) + 4) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// TEMP: phase 9 (after the win pose, then the victory screen): mode bytes + the first draw commands, every
// 10 frames for 8 s, to find what marks the victory screen.
void NineTrace() {
    static uint64_t since = 0;
    static int lastPh = -1;
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        int ph = Read<uint8_t>(st + 0x324E0);
        if (ph != lastPh) { lastPh = ph; since = g_frame; }
        if (ph != 9 || g_frame - since > 480 || (g_frame - since) % 10) return;
        uint8_t* mb = Read<uint8_t*>(game::kModePtr);
        char buf[700]; int n = 0;
        n += _snprintf_s(buf, sizeof(buf), _TRUNCATE, "+%llu mode %02X-%02X-%02X-%02X-%02X-%02X-%02X-%02X |",
                         (unsigned long long)(g_frame - since), mb[0], mb[1], mb[2], mb[3], mb[4], mb[5], mb[6], mb[7]);
        uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
        auto* p = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int cnt = *reinterpret_cast<int*>(app + 0xDBD2C), shown = 0;
        n += _snprintf_s(buf + n, sizeof(buf) - n, _TRUNCATE, " n%d", cnt);
        for (int i = 0; i < cnt && shown < 12; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            auto* d = reinterpret_cast<float*>(p + 0x18);
            if (h[0] == 4) n += _snprintf_s(buf + n, sizeof(buf) - n, _TRUNCATE, " P[%.3f %.3f %.3f]", d[0], d[5], d[9]);
            else n += _snprintf_s(buf + n, sizeof(buf) - n, _TRUNCATE, " %X:%X", h[0], h[3] & 0xFFFF);
            shown++;
            p += h[1] + 0x18;
        }
        Log("clash nine: %s", buf);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// TEMP: the round end, to find when the win pose starts (phase changes + every 15 frames after phase 4).
void EndTrace() {
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        static int lastPh = -1;
        static uint64_t since = 0;
        int ph = Read<uint8_t>(st + 0x324E0);
        if (ph != lastPh) { Log("clash: end trace phase %d -> %d", lastPh, ph); lastPh = ph; since = g_frame; }
        if (ph < 5 || g_frame - since > 600 || (g_frame - since) % 15) return;
        char buf[400]; int n = 0;
        n += _snprintf_s(buf + n, sizeof(buf) - n, _TRUNCATE, "ph%d +%llu t[1..7]=%02X %02X %02X %02X %02X %02X %02X |", ph,
                         (unsigned long long)(g_frame - since), Read<uint8_t>(st + 0x324E1), Read<uint8_t>(st + 0x324E2),
                         Read<uint8_t>(st + 0x324E3), Read<uint8_t>(st + 0x324E4), Read<uint8_t>(st + 0x324E5),
                         Read<uint8_t>(st + 0x324E6), Read<uint8_t>(st + 0x324E7));
        for (int i = 0; i < 6; i++) {
            uintptr_t r = Rec(st, i);
            if (!Read<uint8_t>(r) || Read<uint16_t>(r + game::kCharHealth) == 0) continue;
            n += _snprintf_s(buf + n, sizeof(buf) - n, _TRUNCATE, " r%d %d/%d/%d a%02X x%.0f", i, Read<uint8_t>(r + 4),
                             Read<uint8_t>(r + 5), Read<uint8_t>(r + 6), Read<uint8_t>(r + 0x280), Read<float>(r + 0x50));
        }
        _snprintf_s(buf + n, sizeof(buf) - n, _TRUNCATE, " | cam %.0f,%.0f", Read<float>(st + 0x6914), Read<float>(st + 0x6918));
        Log("clash: %s", buf);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Everything a Hero Clash fight changes, back to the normal game. The hooks installed for Hero Clash stay in
// place for the session and pass through on these flags / values, so they must be normal whenever no Hero
// Clash match is on - also when another mode is picked right after one (2026-11-25, TheSplitScreenGuy: the camera acted
// strangely in a party 1 vs 1 after Hero Clash; Poll used to return before its reset when Hero Clash wasn't
// the selected mode, so the arena-wide edge clamp, zoomed half view / sound pan / on-screen checks, the
// free-for-all flag (tag-ins blocked, partner join-ins skipped) and per-hero meters stayed on).
void ClashReset() {
    if (g_ffa || g_dynCam || g_meterOn || g_oppNopped || (g_clampHalf && *g_clampHalf != 320.f) ||
        (g_halfView && *g_halfView != 320.f) || (g_panDiv && *g_panDiv != 5.f))
        Log("clash: Hero Clash state back to normal (ffa %d, camera %d, meters %d, targets %d, edge clamp %.0f, half view %.0f, pan %.1f)",
            g_ffa, g_dynCam, g_meterOn, g_oppNopped, g_clampHalf ? *g_clampHalf : 0.f, g_halfView ? *g_halfView : 0.f,
            g_panDiv ? *g_panDiv : 0.f);
    if (g_clampHalf) *g_clampHalf = 320.f;   // fighter screen-edge checks: the normal screen
    if (g_halfView) *g_halfView = 320.f;     // move / projectile screen geometry
    if (g_halfViewD) *g_halfViewD = 320.0;
    g_arenaHalf = 0.f;
    g_panHalf = 0.f; g_panC = 0.f;
    if (g_panDiv) *g_panDiv = 5.f;           // normal sound pan
    g_meterOn = false;                       // team meters
    if (g_oppNopped) SetOppStores(false);    // the game's own targets
    g_ffa = false;                           // team hits / team input / tags / partner join-ins / on-screen checks
    g_pointFix = false;
    g_dynCam = false;                        // camera: the game's own (CamLock / ZoomFrame are gated too)
    g_zoom = 1.f;
    g_camLock = 9999;
    g_camY = 9999.f;
    // A regular match's breaking-floor fall (RegFallCam) is not Hero Clash state: ClashReset runs every frame outside
    // Hero Clash, and clearing it here dropped the held camera one frame after each break (2026-12-17: the regular
    // camera slid back to the game's 900 cap while the heroes fell at 1300+). customstage ends it (PartySetFallCam 0).
    if (!InMatch() && !simul::Active()) for (FallState& f : g_falls) f = FallState();
    else if (!Fall().reg) Fall().cam = 0.f;
    g_panel = false;
}
// Test command "ko <record>": that fighter at 0 health.
void DebugKo(int rec) {
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        g_ownKo[rec] = true;
        if (st) { *reinterpret_cast<uint16_t*>(Rec(st, rec) + game::kCharHealth) = 0; *reinterpret_cast<uint16_t*>(Rec(st, rec) + game::kCharRedHealth) = 0; }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    Log("clash: debug: record %d K.O.'d", rec);
}
// Test command "win <record>": every other fighter at 0 health (the round ends with that record the winner).
void DebugWin(int keep) {
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        for (int r = 0; r < 6 && st; r++)
            if (r != keep) {
                g_ownKo[r] = true;
                uintptr_t rec = st + game::kCharRecBase + r * game::kSideBlockStride;
                *reinterpret_cast<uint16_t*>(rec + game::kCharHealth) = 0;
                *reinterpret_cast<uint16_t*>(rec + game::kCharRedHealth) = 0;
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    Log("clash: debug: every fighter but record %d at 0 health", keep);
}

void Poll() {
    // command file ignored (left in place); Hero Clash state back to normal whenever it isn't the mode
    if (!Enabled()) { g_hold = g_order0 = g_log = false; ClashReset(); return; }
    // Hero Clash prototype: half a second into every fight, all six heroes come in (round-start entry for the
    // four teammates) and stay: point gates off for everyone, partner recall skipped.
    static bool spawned = false;
    static uint64_t fightFrames = 0;
    bool fighting = Fighting();
    if (!InMatch()) {
        spawned = false; fightFrames = 0;
        ClashReset();
    }
    if (g_halfView && *g_halfView != 320.f && !ClashView()) { *g_halfView = 320.f; if (g_halfViewD) *g_halfViewD = 320.0; }   // move code: normal screen
    // TEMP: log the points through the round start (every 10 frames until the spawn) to find the intro state.
    if (InMatch() && !spawned && (g_frame % 10) == 0) IntroTrace();
    if (!spawned && IntroStart()) {
        // The points were just put into their intro state (u32 +0x04 = 0x100): the teammates join it.
        spawned = true;
        g_pointFix = PatchFighterCalls();
        if (g_pointFix) Spawn(0);   // 0 = copy the own team point's intro state word
        CameraOn();
        g_traceUntil = g_frame + 600;
    } else if (fighting && ++fightFrames == 30 && !spawned) {
        // No intro seen (Training starts without one): bring them in at neutral.
        spawned = true;
        g_pointFix = PatchFighterCalls();
        if (g_pointFix) Spawn(1);
        CameraOn();
    }
    if (g_log && (g_frame % 30) == 0) Dump("tick");
    if ((g_frame % 15) != 0 || !InMatch() || !input::DevKeys()) return;   // commands wait for the fight (a test tool: party.ini [debug] devKeys=1)
    std::wstring p = CmdPath();
    HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    char buf[512] = {};
    DWORD got = 0;
    ReadFile(f, buf, sizeof(buf) - 1, &got, nullptr);
    CloseHandle(f);
    DeleteFileW(p.c_str());
    char* ctx = nullptr;
    for (char* line = strtok_s(buf, "\r\n", &ctx); line; line = strtok_s(nullptr, "\r\n", &ctx)) {
        Log("clash: cmd '%s'", line);
        unsigned pi = 0, po = 0, pv = 0;
        if (sscanf_s(line, "poke %u %x %x", &pi, &po, &pv) == 3 && pi < 6 && po < 0x738) {   // poke <rec> <hex off> <hex byte>
            Poke(pi, po, pv);
        } else if (sscanf_s(line, "big %u %u", &pi, &po) == 2 && pi < 6 && po <= 400) {   // tests: this fighter at that size (percent, 0 = off)
            BigTest(int(pi), po ? float(po) / 100.f : 0.f);
        } else if (sscanf_s(line, "meter %u %u %u", &pi, &po, &pv) == 3 && pi < 6 && po <= 5) {
            // meter <hero 0-5> <level 0-5> <gauge 0-144>: that hero's own Hero Clash meter (panel tests)
            g_meter[pi].lv = static_cast<uint8_t>(po);
            g_meter[pi].gauge = static_cast<uint16_t>(pv);
        } else if (sscanf_s(line, "half %u", &pv) == 1) {   // half <units>: MvC2's half screen width (320.0)
            SetHalfWidth(static_cast<float>(pv));
        } else if (sscanf_s(line, "camx %d", reinterpret_cast<int*>(&pv)) == 1) {   // camx <x> | camx 9999 = free
            g_camLock = static_cast<int>(pv);
        } else if (sscanf_s(line, "camy %d", reinterpret_cast<int*>(&pv)) == 1) {   // camy <y> | camy 9999 = game's
            g_camY = static_cast<float>(static_cast<int>(pv));
            g_dynCam = false;   // a fixed height asked for
        } else if (sscanf_s(line, "shifty %d", reinterpret_cast<int*>(&pv)) == 1) {   // NDC x 100
            g_shiftY = static_cast<int>(pv) / 100.f;
        } else if (sscanf_s(line, "sprk %d", reinterpret_cast<int*>(&pv)) == 1) {
            g_sprYK = static_cast<int>(pv) / 100.f;
        } else if (sscanf_s(line, "vanillawin %u", &pv) == 1) {   // test: the game's own win logo (screenshots vs ours)
            selui::SetVanillaWin(pv != 0);
        } else if (sscanf_s(line, "winstyle %u", &pv) == 1) {   // test: MvC2-style win text (until the user approves it)
            selui::SetWinStyle(pv != 0);
        } else if (sscanf_s(line, "panel %u", &pv) == 1) {
            g_panel = pv != 0;
        } else if (strncmp(line, "armor", 5) == 0) {   // Boss Clash: break the boss's armor (test)
        BreakArmor("test", 0);
    } else if (sscanf_s(line, "ko %u", &pv) == 1 && pv < 6) {   // ko <record 0-5>: that fighter at 0 health (test)
            DebugKo(static_cast<int>(pv));
        } else if (sscanf_s(line, "win %u", &pv) == 1 && pv < 6) {   // win <record 0-5>: every other fighter K.O.'d (test)
            DebugWin(static_cast<int>(pv));
        } else if (line[0] == 'f' && line[1] == 'a' && line[2] == 'c' && line[3] == 'e' && line[4] == ' ' &&
                   line[5] >= '1' && line[5] <= '6' && line[6] == ' ') {   // face <player 1-6> <l|r>
            g_faceForce[line[5] - '1'] = line[7] == 'l' ? -1 : 1;
        } else if (!strcmp(line, "camauto")) {   // back to the Hero Clash camera after zoom / camx / camy (glaciertest probes)
            if (g_ffa) { g_dynCam = true; g_camLock = 0; g_camY = kClashCamY; }
        } else if (sscanf_s(line, "zoommask %u", &pv) == 1) {
            g_zoomMask = pv;
        } else if (sscanf_s(line, "zoom %u", &pv) == 1) {   // zoom <percent>: 400 = picture 4x smaller, 100 = off
            g_zoom = pv / 100.f;
            g_dynCam = false;   // a fixed zoom asked for
            bool ok = simul::SetDrawFilter(&ZoomFrame);
            Log("clash: draw zoom %.2f (draw filter %s)", g_zoom, ok ? "on" : "NOT installed");
        } else if (!strncmp(line, "smotion", 7)) { shadow::RequestMotionLog(atoi(line + 7)); Log("debug: stage motion log requested");
        } else if (!strncmp(line, "sburst", 6)) { shadow::RequestGeoBurst(atoi(line + 6)); Log("debug: geometry burst dump requested");
        } else if (!strcmp(line, "sdump")) { shadow::RequestDump(); Log("debug: shadow frame dump requested");   // logs\cmds_shadow.txt
        } else if (!strcmp(line, "dump")) Dump("dump");
        else if (sscanf_s(line, "hyperdump %u %u", &pv, &po) >= 1) { g_hyperDumps = static_cast<int>(pv); g_hyperGap = po ? static_cast<int>(po) : 12; po = 0; }
        else if (!strcmp(line, "enter")) Enter();
        else if (!strcmp(line, "spawn")) Spawn(0x100);
        else if (!strcmp(line, "spawn1")) Spawn(1);
        else if (!strcmp(line, "pointfix on")) g_pointFix = PatchFighterCalls();
        else if (!strcmp(line, "pointfix off")) g_pointFix = false;
        else if (!strcmp(line, "idle on")) g_idleBots = true;
        else if (!strcmp(line, "idle off")) g_idleBots = false;
        else if (!strcmp(line, "hold on")) g_hold = true;
        else if (!strcmp(line, "hold off")) g_hold = false;
        else if (!strcmp(line, "order0 on")) g_order0 = true;
        else if (!strcmp(line, "order0 off")) g_order0 = false;
        else if (!strcmp(line, "log on")) g_log = true;
        else if (!strcmp(line, "log off")) g_log = false;
    }
}
}  // namespace clash

// Game-thread timing (TheSplitScreenGuy 2026-12-05: "major stutters" on Titan while the draw-thread frames looked clean): the gap
// between game steps (a stalled game thread = the same picture shown again, invisible to the draw-thread log) and how
// long the mod's own per-step work takes. In a match: every 10 s a summary, each step gap over 30 ms on its own line.
// OnStep calls the game's own step (g_origStep) in the middle: g0..g1 is that call, so "mod work" = the rest.
struct StepTimer {
    LARGE_INTEGER t0, g0 = {}, g1 = {};
    StepTimer() { QueryPerformanceCounter(&t0); }
    ~StepTimer() {
        static LARGE_INTEGER qf = {}, lastStart = {};
        static double sumOwn = 0, maxOwn = 0, maxGap = 0, sumGame = 0, maxGame = 0;
        static int n = 0, slow = 0, logged = 0;
        static ULONGLONG since = GetTickCount64();
        if (!qf.QuadPart) QueryPerformanceFrequency(&qf);
        LARGE_INTEGER t1; QueryPerformanceCounter(&t1);
        auto ms = [&](LONGLONG d) { return double(d) * 1000.0 / double(qf.QuadPart); };
        const bool ran = g0.QuadPart && g1.QuadPart;
        const double game = ran ? ms(g1.QuadPart - g0.QuadPart) : 0.0;
        const double before = ms((ran ? g0.QuadPart : t1.QuadPart) - t0.QuadPart);
        const double after = ran ? ms(t1.QuadPart - g1.QuadPart) : 0.0;
        const double own = before + after;
        const double gap = lastStart.QuadPart ? ms(t0.QuadPart - lastStart.QuadPart) : 0.0;
        lastStart = t0;
        if (!InMatch()) { since = GetTickCount64(); sumOwn = maxOwn = maxGap = sumGame = maxGame = 0; n = slow = logged = 0; return; }
        sumOwn += own; maxOwn = (std::max)(maxOwn, own); maxGap = (std::max)(maxGap, gap); n++;
        sumGame += game; maxGame = (std::max)(maxGame, game);
        if ((gap > 30.0 || own > 4.0 || game > 20.0) && logged < 10) {
            logged++;
            Log("step: long step: gap %.1f ms | mod before game step %.1f, game step %.1f, mod after %.1f", gap, before, game, after);
        }
        if (gap > 30.0) slow++;
        if (GetTickCount64() - since >= 10000 && n) {
            Log("step: %d game steps in 10 s, worst gap %.1f ms, %d over 30 ms | game step %.2f ms avg, %.1f max | mod work %.2f ms avg, %.1f max",
                n, maxGap, slow, sumGame / n, maxGame, sumOwn / n, maxOwn);
            since = GetTickCount64(); sumOwn = maxOwn = maxGap = sumGame = maxGame = 0; n = slow = logged = 0;
        }
    }
};

// Win tally (future-work item 15): once per party Versus match, as the win pose starts (phase S+0x324E0 = 6),
// the winning seats go to selgame's tally (shown on the Versus results screen). Hero Clash: the best hero by
// lives x full health + health; tag team: the side still standing, or at time over the bigger health sum.
// Each seat's winner portrait (its skin's art or the game's) for the results cards (future-work item 36).
void TallyArt(unsigned in) {
    for (int i = 0; i < 6; i++) {
        std::vector<uint32_t> art;
        bool ok = (in & (1u << i)) && artrep::WinnerRgba(i, &art) && art.size() == 256 * 256;
        menuovl::SetImage(i, ok ? art.data() : nullptr);
    }
}
void TallyPoll() {
    static bool armed = false;
    if (g_mode != Mode::Party || Online() || !selgame::TallyMatch() || !InMatch()) { armed = false; return; }
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        if (!st) return;
        const int ph = Read<uint8_t>(st + 0x324E0);
        if (ph == 4) { armed = true; return; }
        if (ph < 6 || !armed) return;
        armed = false;
        const int vm = selgame::VersusMode();
        unsigned in = 0, win = 0;
        int ch[6], hp[6];
        for (int i = 0; i < 6; i++) {
            ch[i] = Read<uint8_t>(clash::Rec(st, i) + 1);
            hp[i] = Read<uint16_t>(clash::Rec(st, i) + game::kCharHealth);
        }
        if (selgame::BossClash()) {   // (time over: the bigger share of health, as clash::JudgeBoss)
            in = (1u << selgame::ClashFighters()) - 1;
            int five = 0;
            for (int i = 0; i < 6; i++) if (i != selgame::kBossRec) five += hp[i];
            const int a = hp[selgame::kBossRec] * 10, b = five * 10 / selgame::BossChallengers();
            win = a == b ? 0 : a > b ? 1u << selgame::kBossRec : in & ~(1u << selgame::kBossRec);
        } else if (selgame::HeroClash() && !selgame::TeamPlay()) {
            const int n = selgame::ClashFighters();
            int best = -1, bestScore = 0;
            bool tie = false;
            for (int i = 0; i < n && i < 6; i++) {
                in |= 1u << i;
                const int score = selgame::ClashLivesLeft(i) * 144 + hp[i];
                if (score > bestScore) { bestScore = score; best = i; tie = false; }
                else if (score == bestScore && score > 0) tie = true;
            }
            if (best >= 0 && !tie) win = 1u << best;
        } else {
            int sum[2] = {};
            // (Ratio: health x the other team's size, as clash::JudgeRatio)
            for (int r = 0; r < 6; r++) sum[r & 1] += hp[r] * (clash::RatioNow() ? selgame::RatioSize((r & 1) ^ 1) : 1);
            for (int s = 0; s < 2; s++)
                for (int k = 0; k < selgame::VersusSize(vm, s); k++) in |= 1u << (s + 2 * k);
            const int side = sum[0] == sum[1] ? -1 : sum[0] > sum[1] ? 0 : 1;
            if (side >= 0) win = in & (side ? 0x2Au : 0x15u);
        }
        TallyArt(in);
        selgame::NoteMatchEnd(win, in, ch);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// ---- Party Edition Arcade (TheSplitScreenGuy 2026-12-19) ------------------------------------------------------------------
// Launched through the Arcade Settings list + Controllers screen (selgame / assign). Team 1 = up to 3 players
// (P1 / P3 / P5), Team 2 = the arcade's own CPU team (its input is held at 0, so no pad can join as a challenger).
// - Title: the mod strips Start outside matches; here Team 1's Start goes through outside the character select
//   (title, continue), and right after the launch Start is pulsed until the first select starts (the players
//   already pressed Start on the Controllers screen).
// - Random stages: the arcade picks each match's stage in FUN_14073F200 (S+0x6D04 = table 0x140A98FE0[route * 8 +
//   match], match = mode +0x81, 7 = stage 08 the final stage; mode +0xAB = 1 for it). Whenever the game writes a new
//   stage (or the match number changes) outside the fight, a random custom stage of the pool is chosen
//   (vsel::ArcadeRandomStage) and its base written there (+ customstage::SetMatchStage), as the stage selector does.
//   The final stage (08) and its Abyss match are never touched (custom stage cleared): the Abyss forms' stage
//   changes are the game's own.
// - Team Brawl: once the first party select is over, every non-Abyss arcade fight runs as a Team Play fight
//   (selgame::SetArcadeBrawlLive -> HeroClash() / TeamPlay() true): 3 heroes vs the CPU's 3 at once. The Abyss
//   match stays the game's own boss fight (one form at a time).
struct ArcState {
    long launch = -1;
    DWORD since = 0;
    bool sawSelect = false;     // a party select ran in this launch
    int lastIdx = -1, forced = -1, pickedIdx = -1;   // pickedIdx: the match whose random pick is in place
    bool pending = false;       // a pick is due but the stage list wasn't there yet
    unsigned sig = 0xFFFFFFFF;  // last logged mode signature
    int logged = 0;
    bool pulse = false;         // Start pulse this frame (after the launch, until the first select)
    bool boss = false;
} g_arc;
bool ArcadeOn() { return g_mode == Mode::Party && !Online() && !g_sessionVanilla && selgame::ArcadeLaunch(); }
// The arcade's character select (mode [1] 1, [2] 1, as the Versus select).
// mb[0]: 0 = title, 1 = attract demo, 2 = a game (Versus select = 02-01-01; the title is 00-01-01)
bool ArcadeSelectMode(const uint8_t* mb) { return mb && mb[0] == 2 && mb[1] == 1 && mb[2] == 1; }
bool ArcadePulse() { return g_arc.pulse; }
bool ArcadeSelectNow() {
    __try { return ArcadeSelectMode(Read<uint8_t*>(game::kModePtr)); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The match right after the select is being loaded (02-01-02-00).
bool ArcadeLoadNow() {
    __try {
        const uint8_t* mb = Read<uint8_t*>(game::kModePtr);
        return mb && mb[0] == 2 && mb[1] == 1 && mb[2] == 2 && mb[3] == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// Heroes on the team that the end screens (ranking, Continue, the ranking after Game Over) show: the players' own;
// 3 again once the attract mode has played a demo fight of its own.
int ArcadeTeamShown() {
    static int shown = 3;
    __try {
        const uint8_t* mb = Read<uint8_t*>(game::kModePtr);
        if (mb && mb[0] == 2) shown = vsel::TeamSize(0);
        else if (mb && mb[0] == 1 && mb[1] != 0 && mb[1] != 6) shown = 3;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return shown;
}
// (own functions: no __try around the strings) Clears the custom match stage; true if one was set.
bool ArcadeClearCustom() {
    const bool had = !customstage::MatchStage().empty();
    customstage::SetMatchStage("");
    return had;
}
// The match's stage is a random / rebuilt pick of the mod (the real final match has none).
bool ArcadeCustomSet() { return !customstage::MatchStage().empty(); }
// -> the base stage to load, -1 = nothing to pick yet
int ArcadePick(int idx, int cur) {
    std::string id;
    if (!selgame::ArcadeRandomStages()) {   // Arcade Order: the rebuilt copy of the arcade's own stage
        if (!vsel::ArcadeRebuiltStage(cur, &id)) {
            if (customstage::List().empty()) return -1;   // list not read yet
            customstage::SetMatchStage("");
            Log("arcade: match %d on built-in stage %02X (no rebuilt copy)", idx, cur);
            return cur;
        }
        customstage::SetMatchStage(id);
        Log("arcade: match %d: rebuilt stage \"%s\" for the arcade's stage %02X", idx, id.c_str(), cur);
        return cur;
    }
    const int base = vsel::ArcadeRandomStage(selgame::ArcadeStagePool(), &id);
    if (base < 0) return -1;
    customstage::SetMatchStage(id);
    Log("arcade: match %d: random stage \"%s\" on base %02X (the arcade's choice was %02X)", idx, id.c_str(), base, cur);
    return base;
}
// The Abyss match on the real final stage (2026-12-26): which form is on the field -> our lamps and green glow follow the
// stage's two changes (the hall falls after form 1; the cave turns red for form 3). Kept until the match ends, eased.
void ArcadeFinalLook() {
    static float gone = 0.f, red = 0.f;
    static int form = 0;
    int now = 0;
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr), tt = Read<uintptr_t>(game::kTeamTablePtr);
        const uint8_t* mb = Read<uint8_t*>(game::kModePtr);
        if (ArcadeOn() && st && tt && mb && mb[0] == 2 && mb[2] == 2 && mb[3] == 3 && mb[0xAB] && Read<uint8_t>(st + 0x6D04) == 0x08) {
            const uintptr_t pt = Read<uintptr_t>(tt + 0x20 + 0x18);
            const uint8_t ch = pt ? Read<uint8_t>(pt + 1) : 0;
            if (vsel::IsBoss(ch)) now = ch - 0x18 + 1;
            if (now < form) now = form;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { now = 0; }
    if (now != form) { form = now; if (form) Log("arcade: Abyss form %d on the field (final stage look)", form); }
    if (!form) { gone = red = 0.f; }
    else {
        gone += ((form >= 2 ? 1.f : 0.f) - gone) * 0.03f;
        red += ((form >= 3 ? 1.f : 0.f) - red) * 0.02f;
    }
    stagelight::SetFinalLook(gone, red);
}
void ArcadeFrame() {
    ArcadeFinalLook();
    if (!ArcadeOn()) {
        if (g_arc.launch >= 0) { g_arc = ArcState(); selgame::SetArcadeBrawlLive(false); }
        return;
    }
    const long L = selgame::Launches();
    if (g_arc.launch != L) {
        g_arc = ArcState();
        g_arc.launch = L;
        g_arc.since = GetTickCount();
        customstage::RefreshList();
        ArcadeClearCustom();   // nothing left over from an earlier game (the random pick sets its own)
        Log("arcade: Party Edition Arcade launched (%d player(s), %s, assists %s, %s, pool %d)", selgame::ArcadePlayers(),
            selgame::ArcadeBrawl() ? "Team Brawl" : "Tag Team", selgame::MatchType() == 1 ? "Each Player" : "On-screen Player",
            selgame::ArcadeRandomStages() ? "random stages" : "arcade order (rebuilt stages)", selgame::ArcadeStagePool());
    }
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        uint8_t* mb = Read<uint8_t*>(game::kModePtr);
        if (!st || !mb) { g_arc.pulse = false; selgame::SetArcadeBrawlLive(false); return; }
        uint8_t& stage = *reinterpret_cast<uint8_t*>(st + 0x6D04);
        const bool fight = InMatch();
        const bool human = mb[0] == 2;   // a game, not the title / attract demo (its 0x84 is set too)
        bool abyssRec = false;
        for (int r = 1; r < 6; r += 2) if (vsel::IsBoss(Read<uint8_t>(st + 0x4478 + size_t(r) * game::kSideBlockStride))) abyssRec = true;
        // (stage 08 = the final stage, unless the random pick chose its rebuilt copy, "decoded-final-stage", for a normal
        // match: that switched Team Brawl off, a plain 1 vs 3; found 2026-12-26)
        g_arc.boss = mb[0xAB] != 0 || (stage == 0x08 && !ArcadeCustomSet()) || abyssRec;
        const bool selPhase = vsel::TeamPhase(0) == vsel::Phase::Chars || vsel::TeamPhase(0) == vsel::Phase::Assist ||
                              vsel::TeamPhase(0) == vsel::Phase::Colors || vsel::TeamPhase(0) == vsel::Phase::Commit;
        if (selPhase && ArcadeSelectMode(mb) && !g_arc.sawSelect) { g_arc.sawSelect = true; Log("arcade: first character select"); }
        // mode trace (to learn the arcade's flow; capped)
        const unsigned sig = (unsigned(mb[1]) << 24) | (unsigned(mb[2]) << 16) | (unsigned(mb[3]) << 8) | mb[4];
        if (sig != g_arc.sig && g_arc.logged < 400) {
            g_arc.sig = sig;
            g_arc.logged++;
            Log("arcade: mode %02X-%02X-%02X-%02X-%02X 4C=%02X match=%d humans=%X%X AB=%d stage=%02X picks=%d/%d fight=%d sel=%d phase0=%d",
                mb[0], mb[1], mb[2], mb[3], mb[4], mb[0x4C], mb[0x81], mb[0x84], mb[0x85], mb[0xAB], stage, PickCount(0), PickCount(1),
                fight ? 1 : 0, selPhase ? 1 : 0, int(vsel::TeamPhase(0)));
        }
        // Start pulse: right after the launch (CAPCOM logo / title / attract demo) until a game starts, at most 120 s.
        g_arc.pulse = !g_arc.sawSelect && mb[0] != 2 && GetTickCount() - g_arc.since < 120000 && (g_frame % 40) < 3;
        // Stages: random or the rebuilt copy of the arcade's own (not the final stage, not the attract demo). The
        // game writes a match's stage (S+0x6D04, FUN_14073F200) at two moments only (seen 2026-12-19): during the
        // select set-up (02-01-01-00/01-xx, match 0; it can write twice: a stage, then its second version) and
        // between matches (02-01-02-01-02, matches 1-7). Outside those windows the byte is left alone (the select
        // screen and the fights use it too). One pick per match: a second write in the same match gets the same
        // random pick again (Arcade Order: the copy of the newer choice).
        const bool stageWin = human && mb[0x4C] != 2 && ((mb[2] == 1 && mb[3] <= 1) || (mb[2] == 2 && mb[3] == 1 && mb[4] >= 2));   // (02-01-02-01-00/01: the last pick still there)
        if (stageWin) {
            const int cur = stage, idx = mb[0x81];
            if (cur != g_arc.forced || idx != g_arc.lastIdx || g_arc.pending) {
                const bool again = idx == g_arc.pickedIdx && !g_arc.pending;
                g_arc.lastIdx = idx;
                if (cur == 0x08 || mb[0xAB]) {
                    if (ArcadeClearCustom() || g_arc.forced != cur)
                        Log("arcade: match %d on stage %02X (final stage) - the game's own stage", idx, cur);
                    g_arc.forced = cur;
                    g_arc.pending = false;
                    g_arc.pickedIdx = -1;
                } else if (again && selgame::ArcadeRandomStages()) {
                    stage = static_cast<uint8_t>(g_arc.forced);   // the game wrote again: keep this match's pick
                } else {
                    const int base = ArcadePick(idx, cur);
                    if (base < 0) {
                        if (!g_arc.pending) Log("arcade: match %d - no stage list yet, the random stage waits", idx);
                        g_arc.pending = true;
                    } else {
                        stage = static_cast<uint8_t>(base);
                        g_arc.forced = base;
                        g_arc.pending = false;
                        g_arc.pickedIdx = idx;
                    }
                }
            }
        }
        // Team Brawl: live once the first select is over, for every fight but the Abyss one (and never in the
        // attract demo or a select).
        const bool live = selgame::ArcadeBrawl() && g_arc.sawSelect && human && !g_arc.boss && !selPhase && !ArcadeSelectMode(mb);
        if (live != selgame::ArcadeBrawlLive()) Log("arcade: Team Brawl %s (match %d, stage %02X%s)", live ? "on" : "off", mb[0x81], stage,
                                                   g_arc.boss ? ", Abyss match: one at a time" : "");
        selgame::SetArcadeBrawlLive(live);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_arc.pulse = false;
    }
}

// The running MvC2 session is an offline Party Edition launch (the carousel entry): the only time any of the mod's
// features or keys may act (audit 2026-12-24). Stays true while F9 has the mod switched off inside such a session.
bool PartySession() { return selgame::Choice() == 1 && !g_sessionVanilla && !Online(); }

void OnStep() {
    StepTimer stepTimer;
    g_frame++;
    // (First, 2026-12-24: everything below already sees this launch's mode; before, a normal MvC2 session ran its
    // first frame with the last session's.)
    // Game-select menu: "Party Edition" launches with the mod, English / Japanese launch vanilla.
    // Applied on every launch from the offline Select Game (also when the choice is the same as last time,
    // e.g. after an online session forced vanilla).
    int choice = selgame::Choice();
    static long lastSerial = -1;
    long serial = selgame::LaunchSerial();
    if (choice != g_lastChoice || serial != lastSerial) {
        g_lastChoice = choice;
        lastSerial = serial;
        if (choice >= 0) {
            g_mode = choice ? g_partyMode : Mode::Off;
            Log("launched from the menu as %s -> mode %s", choice ? "Party Edition" : "vanilla", ModeName(g_mode));
        }
    }

    // Online play stays vanilla: an MvC2 session not launched from the offline Select Game (watcher), or one
    // where an online session showed up, runs with the mod off until the next offline launch.
    if (Online() && !g_sessionVanilla) {
        InterlockedExchange(&g_sessionVanilla, 1);
        selgame::SetSessionVanilla(true);
        Log("online session seen -> vanilla until the next offline launch");
    }
    if (g_sessionVanilla && g_mode != Mode::Off) {
        g_mode = Mode::Off;
        Log("mode -> off (not an offline Party Edition session)");
    }

    const bool partyNow = PartySession();
    shaderfx::SetSession(partyNow);
    input::SetSession(partyNow);
    TallyPoll();
    ArcadeFrame();        // Party Edition Arcade: random stages, Team Brawl on / off (before clash::Poll)
    // The stage selector's custom stage list (names, tabs, thumbnails; TheSplitScreenGuy 2026-12-19: it was read only when the selector
    // opened, so the stages showed up a moment later): read in the background ~1 s after MvC2 starts, again at every
    // party select's start (vsel); an unchanged read costs little and changes nothing (customstage ListThread).
    if (g_frame == 60 && partyNow) customstage::RefreshList();
    if (partyNow) simul::GrowArena();   // the renderer's per-frame vertex arena, grown once after startup (simul.cpp)
    clash::Poll();
    clash::PollStageOnly();
    if (g_frame % 30 == 0 && !clash::Enabled() && input::DevKeys()) {   // test: clash_cmd.txt "sdump" outside Hero Clash too (shadow frame dump)
        std::wstring p = clash::CmdPath();
        if (FILE* cf = _wfopen(p.c_str(), L"rb")) {
            char b[16] = {}; fread(b, 1, 15, cf); fclose(cf);
            unsigned r = 0;
            if (!strncmp(b, "sdump", 5)) { DeleteFileW(p.c_str()); shadow::RequestDump(); Log("debug: shadow frame dump requested"); }
            else if (!strncmp(b, "smotion", 7)) { DeleteFileW(p.c_str()); shadow::RequestMotionLog(atoi(b + 7)); Log("debug: stage motion log requested"); }
            // test: "win N" / "ko N" in a Party Edition Arcade fight (Tag Team: Hero Clash's reader is off)
            else if (ArcadeOn() && InMatch() && sscanf_s(b, "win %u", &r) == 1 && r < 6) { DeleteFileW(p.c_str()); clash::DebugWin(int(r)); }
            // test: "match N" = the arcade's match index (6 in a fight, then "win 0": the Abyss match comes next)
        else if (ArcadeOn() && InMatch() && sscanf_s(b, "match %u", &r) == 1 && r < 7) { DeleteFileW(p.c_str()); Read<uint8_t*>(game::kModePtr)[0x81] = uint8_t(r); Log("arcade: test: match index %u", r); }
        else if (ArcadeOn() && InMatch() && sscanf_s(b, "ko %u", &r) == 1 && r < 6) { DeleteFileW(p.c_str()); clash::DebugKo(int(r)); }
        }
    }
    DrawRematchCover();   // Rematch with the same characters: covers the auto-entered select (game thread)
    AssistMemory();       // assist types kept for a same-characters rematch
    // Stage music choice (music.cpp): only in Party Edition Versus / Training sessions (where the selector runs).
    music::Install();
    music::SetEnabled(g_mode == Mode::Party && !Online() && selgame::VersusMode() >= 0 && !g_sessionVanilla);
    music::SetCycle(customstage::DangerRoomActive());   // Danger Room: a new song when one ends
    music::Tick(InMatch());
    DrawSongBanner();     // "NOW PLAYING" when a fight's song starts
    // All-CPU Hero Clash: the director pad is player 1 only outside the fight (select, stage, music).
    input::SetDirectorLive(!InMatch());
    const bool devKeys = partyNow && input::DevKeys();   // F9 / F10: testing keys, off for players
    bool f10 = devKeys && (GetAsyncKeyState(VK_F10) & 0x8000) != 0;
    if (f10 && !g_f10Down && partyNow) DumpTextures();
    g_f10Down = f10;
    uint8_t* m = Machine();
    auto* cur = reinterpret_cast<uint32_t*>(m + game::kMachCur);

    // F9 cycles off -> direct -> party (edge-triggered; works regardless of window focus).
    bool f9 = devKeys && (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    if (f9 && !g_f9Down && partyNow) {   // (never in a normal MvC2 session: it switched the mod on there)
        g_mode = g_mode == Mode::Off ? Mode::Direct : g_mode == Mode::Direct ? Mode::Party : Mode::Off;
        Log("mode -> %s", ModeName(g_mode));
    }
    g_f9Down = f9;

    // (Runs before the split below: a launch noticed in the frame the split fires reset its team size,
    // so every cell opened its own stage selector - TheSplitScreenGuy 2026-12-08, Hero Clash then Simultaneous.)
    // A new game launched from the settings panel (or MvC2 restarted): a Simultaneous split or final match
    // still running belongs to the old game â€” end it now (before the new game resets MvC2) and reset every
    // cell's select state, so nothing of it carries over (stale views, previews, remap, team size).
    {
        long& seenLaunch = g_seenLaunch;
        long launches = selgame::Launches();
        if (seenLaunch < 0) seenLaunch = launches;
        if (launches != seenLaunch || g_gameRestarted) {
            if (launches != seenLaunch) vsel::ForgetSplit(true);   // a new game from the settings: no old rematch
            seenLaunch = launches;
            g_gameRestarted = false;
            if (simul::Active()) simul::Abort("a new game was launched");
            if (g_followUp) {
                g_followUp = false;
                if (!g_rematchCover) InterlockedExchange(&g_assistRestore, 0);
                Log("final match: dropped (new game)");
            }
            tourney::Stop();
            simul::SetRoundHooks(nullptr, nullptr);
            artrep::SetWinnerArt(nullptr);
            for (int k = 0; k < 3; k++) simul::SetCellPlayers(k, 2 * k, 2 * k + 1);
            input::SetRemap(nullptr);
            for (int k = 0; k < vsel::kInstances; k++) { vsel::SetInstance(k); vsel::Update(false, LogLine); }
            SelectContext(-1);
            vsel::SetSizeOverride(0);
            selui::NewGame();
            for (auto& s : g_bannerSig) s.clear();
        }
        // The split's team size (picks per player) only applies to Simultaneous.
        if (!simul::Active() && !g_followUp && CurrentMatchType() != kMatchSimultaneous) vsel::SetSizeOverride(0);
    }

    // Match Type Simultaneous (Single Hero): split into one match per pick slot once the fight runs.
    // (Duo / Full Team need per-match character loading - not built - and play as Single Hero for now.)
    // Armed before the match loads, the split happens at the match setup with each pair's own pick slot
    // already on point; RequestPairs (tag-in) is only the fallback if that didn't happen.
    // Select split (stage 2): as soon as the party select starts, split it into one cell per pair of players;
    // each cell runs its own party select (picks per player = Fighters: 1 / 2 / 3) and later its own match.
    // Trigger: the normal party select has started (its team phase is set), still no picks entered.
    if (g_mode == Mode::Party && !Online() && CurrentMatchType() == kMatchSimultaneous && g_inputReady &&
        !simul::Active() && !InMatch() && PickCount(0) == 0 &&
        // (either team: with players on the right side only, the left CPU team's phase starts last and the split came after
        // the right side had picked a whole team; Steam Deck, one player in 6P, 2026-12-29)
        (vsel::TeamPhase(0) != vsel::Phase::None || vsel::TeamPhase(1) != vsel::Phase::None)) {
        int mode = selgame::VersusMode();
        int a = selgame::VersusSize(mode, 0), b = selgame::VersusSize(mode, 1);
        int pairs = a < b ? a : b;
        simul::ArmPairs(0);
        clash::InstallInputHook();   // cells' CPU sides (SimulCpu)
        memset(clash::g_simulCpuLogged, 0, sizeof(clash::g_simulCpuLogged));
        simul::SetWordFilter(&SimFilter);
    simul::SetSelectHooks(&SplitStep, &SelectContext, &SplitExtras);
        // Round flow: Single Hero plays a final match between the cells' winners; two matches with 2-3 heroes each that
        // end 1-1 play a deciding round (2026-12-24); three matches with 2-3 heroes: the majority wins.
        // Knockout tournament: each round is a split of its own (3, then 1, then 1 matches), no team result.
        const bool tour = selgame::Tournament() && pairs == 3;
        if (!tour) tourney::Stop();
        else if (!tourney::TakeNext()) tourney::Start(selgame::Fighters() + 1, selgame::LosersBracket(), selgame::RoundRobin(), selgame::OneAtATime()), tourney::SetRepick(selgame::NewTeams());
        if (tour) pairs = tourney::Cells();
        for (int k = 0; k < 3; k++) simul::SetCellPlayers(k, tour ? tourney::Player(k, 0) : 2 * k, tour ? tourney::Player(k, 1) : 2 * k + 1);
        simul::SetRoundHooks(tour ? &TourneyRoundOver : nullptr, tour ? &TourneyRoundGo : nullptr, tour ? &TourneyFightOver : nullptr);
        simul::SetStaleHook([] { return LaunchPending(); });
        simul::SetFollowUpHook(!tour && (selgame::Fighters() == 0 || pairs == 2) ? &StartFollowUp : nullptr);
        simul::SetWinScreenHook(&CellWinScreen);
        vsel::SetSizeOverride(selgame::Fighters() + 1);
        simul::SetCellTeamSize(selgame::Fighters() + 1);
        vsel::ForgetSplit(false);
        for (int k = 0; k < vsel::kInstances; k++) { vsel::SetInstance(k); vsel::Update(false, LogLine); }
        vsel::SetInstance(0);   // every cell's select restarts with the cell team size
        simul::RequestSelectSplit(pairs);
        static int logged = 0;
        if (logged++ < 3) {
            uint8_t* mb = Read<uint8_t*>(game::kModePtr);
            Log("simultaneous: select split into %d cells, %d pick(s) per player (picks %d/%d team %llX mode %02X-%02X-%02X-%02X-%02X)",
                pairs, selgame::Fighters() + 1, PickCount(0), PickCount(1), (unsigned long long)Read<uintptr_t>(game::kTeamTablePtr),
                mb ? mb[0] : 0xEE, mb ? mb[1] : 0xEE, mb ? mb[2] : 0xEE, mb ? mb[3] : 0xEE, mb ? mb[4] : 0xEE);
        }
    }
    if (false && g_mode == Mode::Party && !Online() && CurrentMatchType() == kMatchSimultaneous) {   // old fight-start split
        bool fight = InMatch();
        int n = vsel::TeamSize(0) < vsel::TeamSize(1) ? vsel::TeamSize(0) : vsel::TeamSize(1);
        if (!fight && !simul::Active()) simul::ArmPairs(n);
        if (fight && !g_simLaunched) {
            g_simLaunched = true;
            if (!simul::Active()) {
                simul::RequestPairs(n);
                Log("simultaneous: %d pair matches via tag-in (setup split missed; fighters setting %d)", n, selgame::Fighters());
            } else {
                Log("simultaneous: %d pair matches (fighters setting %d)", n, selgame::Fighters());
            }
        } else if (!fight) {
            g_simLaunched = false;
        }
    } else {
        simul::ArmPairs(0);
    }

    // Simultaneous game end (final match, or the cell the game ended through): the winner screen says
    // "TEAM n WINS". Until the next select starts.
    {
        static bool endedWas = false;
        static bool simEnd = false;
        bool ended = simul::EndedByGameOver();
        if (ended && !endedWas) simEnd = true;
        endedWas = ended;
        if ((vsel::TeamPhase(0) != vsel::Phase::None || vsel::TeamPhase(1) != vsel::Phase::None) && !g_followUp) simEnd = false;
        selui::SetTeamWin(g_mode == Mode::Party && (g_followUp || simEnd));   // (Team Play: the results scoreboard names the team; this overlay leaked onto it)
        int champSide = 0;
        const int champ = simEnd && selgame::Tournament() ? tourney::Champion(&champSide) : -1;
        selui::SetChampion(champ, champSide);
        selui::SetPlayerWin(g_mode == Mode::Party && !Online() && selgame::HeroClash() && !selgame::TeamPlay());
        selui::SetPanelBoost(simul::SelectSplit() ? 2.5f : 1.f);   // split cells: bigger skin panel
    }

    // Simultaneous on 2 monitors (Versus Settings "Screens: 2 Monitors"): screen 2's window + what it shows.
    {
        const int vm = selgame::VersusMode();
        const bool want = g_mode == Mode::Party && !Online() && vm >= 0 && !selgame::TrainingLaunch() &&
                          selgame::MatchType() == 2 && selgame::Screens() >= 2;
        monitors::Update(want, want ? selgame::VersusSize(vm, 0) : 2);
    }

    // Simultaneous prototype (F4 fork / F3 view / Shift+F4 self-test): steps every match itself.
    if (g_mode == Mode::Party && !Online() && g_inputReady && simul::Frame(&InMatch, &SimStep, &SimWord, &SimConnected)) {
        // The split steps every match itself; the party select must not think a select is still running
        // (its overlays latched onto a super's 3D cut-in and drew select previews in match 1). In the select
        // split every cell runs its own select (SplitStep), so it is left alone.
        if (!simul::SelectSplit()) vsel::Update(false, LogLine);
        return;
    }

    // 1 vs 1 with 2-3 heroes per player: each player runs their whole team, so only players 1 / 2 are live
    // (a connected 3P..6P would otherwise own a slot); vsel lets the connected teammate pick every slot and
    // ActingPlayer routes every fighter to them, as in a Simultaneous cell.
    if (!simul::Active()) {
        static const int kSoloMap[6] = {0, 1, -1, -1, -1, -1};
        int mode = selgame::VersusMode();
        bool solo = g_mode == Mode::Party && !Online() && mode >= 0 && CurrentMatchType() != kMatchSimultaneous &&
                    !g_followUp && selgame::VersusSize(mode, 0) == 1 && selgame::VersusSize(mode, 1) == 1 &&
                    selgame::TeamPicks(mode, 0) > 1;
        static bool applied = false;   // only undo our own map (the final match keeps its own remap)
        if (solo) { input::SetRemap(kSoloMap); applied = true; }
        else if (applied) { input::SetRemap(nullptr); applied = false; }
    }

    // Party Versus with Team 2 left empty on the Controllers screen: the collection's Versus Menu
    // "Opponent" (machine +0x814: 0 Human, 1 CPU) is forced to CPU, so a second pad can't take the side
    // over as the collection's guest. The player's own value comes back when that no longer applies.
    // Never started during a match (2026-12-26): controllers dropping out in a fight made the game keep the CPU on that
    // side even after they were back; the fighter waits for its controller instead, as Team 1's always did.
    {
        static int savedOpp = -1;
        bool cpu = g_mode == Mode::Party && !Online() && g_inputReady && selgame::VersusMode() >= 0 &&
                   !selgame::TrainingLaunch() && !simul::Active() && !SideHasPlayers(1);
        uint8_t* mach = Machine();
        uint8_t* opp = mach ? mach + 0x814 : nullptr;
        if (!opp) {
        } else if (cpu && savedOpp < 0 && InMatch()) {
        } else if (cpu) {
            if (savedOpp < 0) { savedOpp = *opp; Log("versus: Team 2 empty -> Opponent CPU (was %d)", savedOpp); }
            // future-work item 12 (2026-12-10): a whole line-up loaded for the empty team - Opponent Human for the
            // rest of the select, so the game takes team 2's picks at the same time as team 1's (with CPU it takes
            // them only after team 1). CPU again once the match loads (tested: every fighter fights as usual).
            const uint8_t want = vsel::LineupBoth() && !InMatch() ? 0 : 1;
            if (*opp != want) Log("versus: Opponent -> %s (%s)", want ? "CPU" : "Human", want ? "match" : "line-up loaded: both teams pick at once");
            *opp = want;
        } else if (savedOpp >= 0) {
            *opp = static_cast<uint8_t>(savedOpp);
            Log("versus: Opponent restored to %d", savedOpp);
            savedOpp = -1;
        }
    }

    {   // one line whenever the ratio goes on or off (launches, mode changes)
        static bool was = false;
        const bool now = clash::RatioNow();
        if (now != was) { was = now; Log("ratio: %s", now ? "on" : "off"); }
    }
    if (clash::RatioNow() || clash::BossNow()) {
        clash::InstallRatio();
        if (!InMatch()) { memset(clash::g_ratioCarry, 0, sizeof(clash::g_ratioCarry)); clash::g_ratioLogged = 0; }
    }
    if (!Online() && clash::SeatedSides()) clash::InstallInputHook();   // a seated team is never the CPU's (SeatedSidesHuman)

    // Simultaneous select: update virtual cursors (players 3..6) before routing uses them.
    vsel::SetPartyActive(g_mode == Mode::Party && !Online());
    // Abyss art in the game's own texture fills (winner screen, select banners): only with a player-picked Abyss
    // in a Party Edition launch (TheSplitScreenGuy 2026-12-14: arcade Abyss untouched).
    artrep::SetBossArt(g_mode == Mode::Party && !Online() && (vsel::BossPicked(0) || vsel::BossPicked(1)));
    {
        bool sel = false;
        if (g_mode == Mode::Party && !Online() && g_inputReady) {
            sel = !InMatch() && PickCount(0) >= 0 && PickCount(1) >= 0;
            // Arcade: only the arcade's own select mode (not the title / continue / VS screens). Team 2 is the CPU's: its
            // pick count isn't needed (after a Continue it can still hold the lost match's value).
            if (ArcadeOn()) sel = ArcadeSelectNow() && PickCount(0) >= 0;
        }
        vsel::Update(sel, LogLine);
    }

    if (!Online() && g_inputReady) {
        if (g_mode == Mode::Direct) {
            if (input::Connected(0)) cur[0] = input::Word(0);
            if (input::Connected(1)) cur[1] = input::Word(1);
        } else if (g_mode == Mode::Party) {
            uint32_t w;
            if (PartyWord(0, &w)) cur[0] = w;
            if (PartyWord(1, &w)) cur[1] = w;
            for (int p = 0; p < 6; p++) g_prevPad[p] = input::Connected(p) ? input::Word(p) : 0;
        }
    }

    // Log point changes (cheap string compare; at most a few lines per tag).
    if ((g_frame & 7) == 0) {
        char s[256];
        DescribePoint(s, sizeof(s));
        if (strcmp(s, g_lastState) != 0) {
            strcpy_s(g_lastState, s);
            Log("frame %llu: %s", (unsigned long long)g_frame, s);
        }
    }

    simul::BeforeStep(&InMatch);  // Simultaneous: snapshot while armed for the match start
    KillFillers();
    clash::Force();
    clash::AbyssMask(cur);
    clash::AbyssChain();
    QueryPerformanceCounter(&stepTimer.g0);
    g_origStep();
    QueryPerformanceCounter(&stepTimer.g1);
    ArcadeFrame();        // (again right after the step: a stage the arcade just chose is replaced before its load)
    clash::Force();
    KillFillers();
    clash::AbyssChain();
    FollowUpFrame();
    if (g_mode == Mode::Party && !Online()) RefreshBanners(0);
    simul::AfterStep(&SimStep, &InMatch);   // ... and split into pair matches if this step started it

    UpdateCursorColors();
}

// ---- Render hook: draw overlays after the game has recorded its frame ----------------------------
StepFn g_origRender = nullptr;
// F8 (debug): dump this frame's recorded draw commands to logs\cmds.txt. Command buffer: app+0xDBD08
// start, app+0xDBD2C count; each = {kind, size, count, tex, p6, p7, data[size]}.
bool g_f8Down = false;
bool g_f11Down = false;

// True when the focused window belongs to the game (so F11 typed in the browser doesn't reopen it).
bool GameFocused() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}
bool g_f7Down = false;

// party.ini [debug] artlog=1: log every explicit art upload (FUN_140845830(index, src) -> FUN_140048910;
// select / VERSUS / winner / HUD art, not the per-frame sprite tiles) with the texture id, size, format,
// the source as an emulated address (0x0C000000 + offset in gfx[1]) and its first bytes â€” to find which
// game file each kind of character art comes from. The function is replaced by this copy (14-byte jmp).
std::vector<std::pair<uint32_t, uint32_t>> g_artSeen;
uint64_t HookArtUpload(int index, uint8_t* src) {
    uintptr_t gfx = *reinterpret_cast<uintptr_t*>(0x142EF0AB0);
    uint32_t id = uint32_t(index + *reinterpret_cast<int*>(gfx + 0x1E0098));
    if (id >= 0x1000) return 1;
    uint8_t* rec = reinterpret_cast<uint8_t*>(gfx + uintptr_t(id) * 0x18 + 0x1E00A0);
    if (*reinterpret_cast<uint16_t*>(rec) == 0) return 1;
    uint16_t fmt = *reinterpret_cast<uint16_t*>(rec + 2), w = *reinterpret_cast<uint16_t*>(rec + 6),
             h = *reinterpret_cast<uint16_t*>(rec + 8);
    uintptr_t ram = *reinterpret_cast<uintptr_t*>(gfx + 8);
    uint32_t emu = uint32_t(reinterpret_cast<uintptr_t>(src) - ram + 0xC000000);
    bool seen = false;
    for (auto& e : g_artSeen) if (e.first == id && e.second == emu) seen = true;
    if (!seen && g_artSeen.size() < 4000) {
        g_artSeen.emplace_back(id, emu);
        char hex[3 * 16 + 1] = {};
        __try { for (int i = 0; i < 16; i++) snprintf(hex + i * 3, 4, "%02X ", src[0x800 + i]); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        Log("art: tex 0x%03X %ux%u fmt 0x%03X src emu 0x%08X  bytes@+0x800 %s", id, w, h, fmt, emu, hex);
    }
    reinterpret_cast<void (*)(uint32_t, uint32_t, uint32_t, uint32_t, void*)>(0x140048910)(id, w, h, fmt, src);
    return 0;
}
// The texture fill FUN_14004D290(app, id, w, h, fmt, src) (every texture created or updated from game data:
// texture packs of the VERSUS / winner / HUD screens included) replaced by an identical copy that also saves
// the source data of non-tile textures (ids >= 0x310) to logs\art\t_<id>_<n>.bin.
std::vector<std::pair<uint32_t, uintptr_t>> g_texSeen;
void LogTexFill(uint32_t id, uint32_t w, uint32_t h, uint32_t fmt, const uint8_t* src) {
    if (id >= 0x310 && g_texSeen.size() < 3000) {
        bool seen = false;
        for (auto& s : g_texSeen) if (s.first == id && s.second == reinterpret_cast<uintptr_t>(src)) seen = true;
        if (!seen) {
            g_texSeen.emplace_back(id, reinterpret_cast<uintptr_t>(src));
            uint32_t df = fmt >> 8;
            size_t size = df == 3 || df == 4 ? 0x800 + size_t(w) * h / 4 : df == 5 || df == 6 ? size_t(w) * h / 2 :
                          df == 7 || df == 8 ? size_t(w) * h : size_t(w) * h * 2;
            uintptr_t gfx = *reinterpret_cast<uintptr_t*>(0x142EF0AB0);
            uintptr_t ram = *reinterpret_cast<uintptr_t*>(gfx + 8), packBase = *reinterpret_cast<uintptr_t*>(gfx + 0x1E0088);
            wchar_t name[MAX_PATH];
            wchar_t artDir[MAX_PATH];
            swprintf_s(artDir, L"%s\\art", partylog::Dir().c_str());
            swprintf_s(name, L"%s\\t_%03X_%04zu.bin", artDir, id, g_texSeen.size());
            CreateDirectoryW(artDir, nullptr);
            __try {
                if (FILE* f = _wfopen(name, L"wb")) { fwrite(src, 1, size, f); fclose(f); }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
            Log("artt: tex 0x%03X %ux%u fmt 0x%03X size 0x%zX emu 0x%08llX pack+0x%llX -> t_%03X_%04zu.bin", id, w, h, fmt, size,
                (unsigned long long)(reinterpret_cast<uintptr_t>(src) - ram + 0xC000000),
                (unsigned long long)(reinterpret_cast<uintptr_t>(src) - packBase), id, g_texSeen.size());
        }
    }
}
// The game's texture fill (map the engine texture, convert the PowerVR data into it, unmap), with the
// per-skin art replacements (artrep) and the optional art log.
std::vector<uint8_t> g_artData;
void HookTexFill(uintptr_t app, uint32_t id, uint32_t w, uint32_t h, uint32_t fmt, const uint8_t* src) {
    if (id >= 0x1000) return;
    void* obj = *reinterpret_cast<void**>(app + uintptr_t(id) * 8 + 0xD0500);
    if (!obj || !src) return;
    if (g_artLog) LogTexFill(id, w, h, fmt, src);
    uint32_t useFmt = fmt;
    if (artrep::Replace(id, w, h, fmt, src, &g_artData, &useFmt)) src = g_artData.data();
    else useFmt = fmt;
    alignas(16) uint8_t mapped[16] = {};
    reinterpret_cast<void (*)(void*, void*, uint32_t, uint32_t, uint64_t, uint8_t)>(0x140272700)(obj, mapped, 0, 3, 0, 0);
    reinterpret_cast<void (*)(uintptr_t, uint32_t, void*, const void*, uint32_t, uint32_t, uint32_t)>(0x14004BA50)(
        app, useFmt, mapped, src, w, h, 0);
    reinterpret_cast<void (*)(void*, uint32_t)>(0x140272EA0)(*reinterpret_cast<void**>(app + uintptr_t(id) * 8 + 0xD0500), 0);
}

void PatchJmp(uintptr_t at, const void* to, const uint8_t* expect, size_t n, const char* what) {
    auto* fn = reinterpret_cast<uint8_t*>(at);
    if (memcmp(fn, expect, n) != 0) { Log("art log: %s: unexpected bytes, not hooked", what); return; }
    uint8_t patch[14] = {0xFF, 0x25, 0, 0, 0, 0};
    uintptr_t t = reinterpret_cast<uintptr_t>(to);
    memcpy(patch + 6, &t, 8);
    DWORD old;
    if (!VirtualProtect(fn, sizeof(patch), PAGE_EXECUTE_READWRITE, &old)) return;
    memcpy(fn, patch, sizeof(patch));
    VirtualProtect(fn, sizeof(patch), old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, sizeof(patch));
    Log("art log: %s hooked", what);
}

// VERSUS screen hexagons (TheSplitScreenGuy 2026-12-14: three Abyss forms showed one hexagon). FUN_14073E540(i), i = 0..5
// (side i / 3, pick i % 3), makes hexagon i - except the arcade boss rule: pick 0 holding 0x18 or pick 2 holding
// 0x1A (record +0x6C0, read as S + 0x4478 + rec * 0x738) gets none, so the arcade Abyss team (0x18, 0x19, 0x1A)
// shows only its middle one. For a team with a player-picked Abyss in the Party Edition entry the check sees
// 0x19 for the call; the arcade boss (and anything outside the party entry) runs the game's rule untouched.
constexpr uintptr_t kVsHex = 0x14073E540;
constexpr uint8_t kVsHexPrologue[16] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x63, 0xD9,
                                        0xB8, 0x56, 0x55, 0x55, 0x55, 0xF7, 0xEB};
using VsHexFn = void (*)(int);
VsHexFn g_vsHexOrig = nullptr;
void VsHex(int i) {
    const int side = i / 3, pick = i % 3;
    uint8_t* c = nullptr;
    uint8_t keep = 0;
    if (i >= 0 && i < 6 && pick != 1 && g_mode == Mode::Party && !Online() && vsel::BossPicked(side)) {
        __try {
            uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
            uint8_t* p = st ? reinterpret_cast<uint8_t*>(st + 0x4478 + size_t(side + pick * 2) * game::kSideBlockStride) : nullptr;
            if (p && *p == (pick == 0 ? 0x18 : 0x1A)) { keep = *p; *p = 0x19; c = p; }
        } __except (EXCEPTION_EXECUTE_HANDLER) { c = nullptr; }
    }
    g_vsHexOrig(i);
    if (c) {
        __try { *c = keep; } __except (EXCEPTION_EXECUTE_HANDLER) {}
        static int logged = 0;
        if (logged++ < 4) Log("abyss: VERSUS hexagon %d kept (player-picked Abyss team, arcade boss rule skipped)", i);
    }
}
void InstallVsHex() {
    if (g_vsHexOrig) return;
    g_vsHexOrig = reinterpret_cast<VsHexFn>(clash::EntryDetour(kVsHex, kVsHexPrologue, sizeof(kVsHexPrologue), reinterpret_cast<void*>(&VsHex)));
    if (!g_vsHexOrig) Log("abyss: VERSUS hexagon setup 14073E540 unexpected, not hooked");
}

// Abyss partner HUD bars (TheSplitScreenGuy 2026-12-14: "the health bars for the other abyss dont appear"). FUN_140652200(i) makes
// fighter i's partner-row bar at round start; for a record with a boss-form flag (+0x56C & 0x7000000) it takes the
// arcade boss layout (table index + 0x12), not the partner row. For a player-picked Abyss team in Party Edition the
// flag is hidden during that call; the bar's per-frame routine (0x1406516E0) also skips flagged records, so
// clash::AbyssChain keeps the flag off waiting Abyss forms (the game sets it again when one comes in).
constexpr uintptr_t kPartnerBar = 0x140652200;
constexpr uint8_t kPartnerBarPrologue[16] = {0x40, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x38,
                                             0x4C, 0x63, 0xF9, 0x41, 0xB0, 0x01, 0x33, 0xC9};
using PartnerBarFn = void (*)(int);
PartnerBarFn g_partnerBarOrig = nullptr;
void PartnerBar(int i) {
    uint32_t* flags = nullptr;
    uint32_t keep = 0;
    __try {
        if (i >= 0 && i < 6 && clash::ChainSide(i & 1)) {
            const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
            const uintptr_t r = st + 0x3DB8 + static_cast<uintptr_t>(i) * 0x738;
            if (st && vsel::IsBoss(Read<uint8_t>(r + 1)) && (Read<uint32_t>(r + 0x56C) & 0x7000000u)) {
                flags = reinterpret_cast<uint32_t*>(r + 0x56C);
                keep = *flags;
                *flags = keep & ~0x7000000u;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { flags = nullptr; }
    g_partnerBarOrig(i);
    if (flags) {
        *flags = keep;
        static int logged = 0;
        if (logged++ < 12) Log("abyss: rec%d partner HUD bar made in the partner row (boss layout skipped)", i);
    }
}
void InstallPartnerBar() {
    if (g_partnerBarOrig) return;
    g_partnerBarOrig = reinterpret_cast<PartnerBarFn>(clash::EntryDetour(kPartnerBar, kPartnerBarPrologue, sizeof(kPartnerBarPrologue), reinterpret_cast<void*>(&PartnerBar)));
    if (!g_partnerBarOrig) Log("abyss: partner HUD bar setup 140652200 unexpected, not hooked");
}

// FUN_140613390 = MvC2's palette upload (each step, dirty source slots only): the skins' colours go in right before it
// (2026-12-26; before, a colour the step wrote was on screen for one frame until skins::Apply after the render).
constexpr uintptr_t kPalUpload = 0x140613390;
constexpr uint8_t kPalUploadPrologue[15] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18};
using PalUploadFn = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t);
PalUploadFn g_palUploadOrig = nullptr;
uint64_t PalUpload(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    if (g_mode == Mode::Party && !Online()) skins::BeforeUpload(simul::Active() ? simul::LiveMatch() : 0);
    return g_palUploadOrig(a, b, c, d);
}
void InstallPalUpload() {
    if (g_palUploadOrig) return;
    g_palUploadOrig = reinterpret_cast<PalUploadFn>(clash::EntryDetour(kPalUpload, kPalUploadPrologue, sizeof(kPalUploadPrologue), reinterpret_cast<void*>(&PalUpload)));
    if (!g_palUploadOrig) Log("skins: palette upload 140613390 unexpected, not hooked");
}

// Always on (per-skin art replacements need it).
void InstallTexFill() {
    InstallVsHex();
    InstallPartnerBar();
    InstallPalUpload();
    const uint8_t fillExpect[6] = {0x81, 0xFA, 0x00, 0x10, 0x00, 0x00};   // cmp edx, 0x1000
    PatchJmp(0x14004D290, reinterpret_cast<const void*>(&HookTexFill), fillExpect, 6, "texture fill");
}
void InstallArtLog() {
    auto* fn = reinterpret_cast<uint8_t*>(0x140845830);
    const uint8_t expect[4] = {0x48, 0x83, 0xEC, 0x38};   // sub rsp, 0x38
    if (memcmp(fn, expect, 4) != 0) { Log("art log: unexpected bytes, not installed"); return; }
    uint8_t patch[14] = {0xFF, 0x25, 0, 0, 0, 0};
    uintptr_t to = reinterpret_cast<uintptr_t>(&HookArtUpload);
    memcpy(patch + 6, &to, 8);
    DWORD old;
    if (!VirtualProtect(fn, sizeof(patch), PAGE_EXECUTE_READWRITE, &old)) return;
    memcpy(fn, patch, sizeof(patch));
    VirtualProtect(fn, sizeof(patch), old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, sizeof(patch));
    Log("art log: installed");
}

void DumpCommands(const wchar_t* path = nullptr) {   // (nullptr: <logs>\cmds.txt)
    wchar_t defPath[MAX_PATH];
    if (!path) { swprintf_s(defPath, L"%s\\cmds.txt", partylog::Dir().c_str()); path = defPath; }
    uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
    if (!app) return;
    FILE* f = _wfopen(path, L"w");
    if (!f) return;
    __try {
        auto* p = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            uint32_t kind = h[0], size = h[1], count = h[2], tex = h[3];
            fprintf(f, "#%d kind=%X size=%X count=%u tex=%X p6=%X p7=%X\n", i, kind, size, count, tex, h[4], h[5]);
            auto* d = reinterpret_cast<float*>(p + 0x18);
            auto* du = reinterpret_cast<uint32_t*>(p + 0x18);
            uint32_t t = tex & 0xFFFF;
            bool dump = (kind < 0x100 && size <= 0x80) || t == 0x813 || t == 0x814 || t == 0x81C ||
                        t == 0x81D || t == 0x810 || t == 0x811 || (kind >= 0x2000 && kind <= 0x2003) || kind == 0x4000;
            if (dump) {
                uint32_t words = size / 4, stride = count ? size / count / 4 : words;
                if (kind < 0x100) stride = words;
                for (uint32_t w = 0; w < words && w < 4000; w++) {
                    if (w % stride == 0) fprintf(f, "   ");
                    float a = d[w] < 0 ? -d[w] : d[w];
                    if (du[w] == 0 || (a > 1e-4f && a < 1e5f)) fprintf(f, " %.4g", d[w]);
                    else fprintf(f, " %08X", du[w]);
                    if (w % stride == stride - 1) fprintf(f, "\n");
                }
                fprintf(f, "\n");
            }
            p += size + 0x18;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(f, "!! exception\n");
    }
    fclose(f);
    Log("F8: command dump -> %ls", path);
}


// F7 (debug): log every entry of the texture update queue for the next frames (before the frame
// submit drains it). Queue: [machine+0x208] entries {type, id, w, h, fmt, size, data[size]}, count at
// [machine+0x210]; type 0 -> FUN_140048910 (texture), else FUN_1400488E0 (small/paletted table).
int g_queueFrames = 0;
void DumpQueue() {
    __try {
        uintptr_t mach = *reinterpret_cast<uintptr_t*>(game::kMachinePtr);
        if (!mach) return;
        auto* e = *reinterpret_cast<int**>(mach + 0x208);
        int count = *reinterpret_cast<int*>(mach + 0x210);
        Log("queue: %d entries", count);
        if (!e) return;
        for (int i = 0; i < count && i < 200; i++) {
            int type = e[0], id = e[1], w = e[2], h = e[3], fmt = e[4], size = e[5];
            Log("  q%d type %d id 0x%X %dx%d fmt 0x%X size 0x%X first %08X %08X", i, type, id, w, h, fmt, size, e[6], e[7]);
            e = reinterpret_cast<int*>(reinterpret_cast<uint8_t*>(e + 6) + size);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("queue: exception");
    }
}

// artlog: texture-queue entries that aren't sprite tiles (ids >= 0x200) -> logs\art\q_<id>_<n>.bin (first
// time each id + data start is seen), to find which game file each piece of character art comes from.
std::vector<std::pair<uint32_t, uint32_t>> g_qSeen;
void LogArtQueue() {
    __try {
        uintptr_t mach = *reinterpret_cast<uintptr_t*>(game::kMachinePtr);
        if (!mach) return;
        auto* e = *reinterpret_cast<int**>(mach + 0x208);
        int count = *reinterpret_cast<int*>(mach + 0x210);
        for (int i = 0; e && i < count && i < 400; i++) {
            int type = e[0], id = e[1], w = e[2], h = e[3], fmt = e[4], size = e[5];
            auto* data = reinterpret_cast<uint8_t*>(e + 6);
            if (id >= 0x200 && size > 0x40 && g_qSeen.size() < 2000) {
                uint32_t key = *reinterpret_cast<uint32_t*>(data + size / 2);
                bool seen = false;
                for (auto& s : g_qSeen) if (s.first == uint32_t(id) && s.second == key) seen = true;
                if (!seen) {
                    g_qSeen.emplace_back(id, key);
                    wchar_t name[MAX_PATH];
                    wchar_t artDir[MAX_PATH];
                    swprintf_s(artDir, L"%s\\art", partylog::Dir().c_str());
                    swprintf_s(name, L"%s\\q_%03X_%03zu.bin", artDir, id, g_qSeen.size());
                    CreateDirectoryW(artDir, nullptr);
                    if (FILE* f = _wfopen(name, L"wb")) { fwrite(data, 1, size, f); fclose(f); }
                    Log("artq: type %d tex 0x%03X %dx%d fmt 0x%03X size 0x%X -> q_%03X_%03zu.bin", type, id, w, h, fmt, size, id, g_qSeen.size());
                }
            }
            e = reinterpret_cast<int*>(reinterpret_cast<uint8_t*>(e + 6) + size);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

int StageNow() {
    __try {
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        return st ? Read<uint8_t>(st + 0x6D04) : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// Draw-thread command rewrite: sprite shadows (shadow.cpp) first, then the stage atmosphere (atmos.cpp)
// on the result. The stage lights (stagelight.cpp) take the frame's stage camera from the commands first.
// Final draw merging (Deck 2026-12-19: Proton's translation thread is the Deck's limit; its cost goes by the number of
// draws, not their size). After every pass: a 3D triangle-list draw (0x2001 / 0x2003, 40-byte vertices) right after
// one with the same header (kind, texture, list, flags) joins it - the same triangles in the same order with the same
// state = the same picture, one draw. Strips (0x2000 / 0x2002) never join. In place (the stream only shrinks).
// Up to 3000 vertices a draw (customstage's model chunk size, known good). [debug] noMerge=1 = off (A/B).
volatile LONG g_mgPackets = 0, g_mgJoined = 0, g_mgFrames = 0;
bool g_mgOff = plat::DefNoMerge() != 0;
void MergeDraws(std::vector<uint8_t>& out, int& outBytes, int& outCount) {
    if (g_mgOff || outBytes <= 0 || size_t(outBytes) > out.size()) return;
    uint8_t* b = out.data();
    int r = 0, w = 0, n = 0, joined = 0;
    long last = -1;   // write offset of the last draw that can take more
    for (int i = 0; i < outCount && r + 0x18 <= outBytes; i++) {
        const uint32_t* h = reinterpret_cast<const uint32_t*>(b + r);
        const uint32_t kind = h[0], size = h[1], cnt = h[2];
        const int len = int(size) + 0x18;
        if (r + len > outBytes) { memmove(b + w, b + r, size_t(outBytes - r)); w += outBytes - r; n += outCount - i; r = outBytes; break; }
        const bool list = (kind == 0x2001 || kind == 0x2003) && cnt && size == cnt * 40 && cnt % 3 == 0;
        if (list && last >= 0) {
            uint32_t* p = reinterpret_cast<uint32_t*>(b + last);
            if (p[0] == kind && p[3] == h[3] && p[4] == h[4] && p[5] == h[5] && p[2] + cnt <= 3000 && long(w) == last + 0x18 + long(p[1])) {
                memmove(b + w, b + r + 0x18, size);
                p[1] += size; p[2] += cnt;
                w += int(size); r += len; joined++;
                continue;
            }
        }
        if (w != r) memmove(b + w, b + r, size_t(len));
        last = list ? long(w) : -1;
        w += len; r += len; n++;
    }
    if (r < outBytes) { memmove(b + w, b + r, size_t(outBytes - r)); w += outBytes - r; }
    InterlockedExchangeAdd(&g_mgPackets, n + joined);
    InterlockedExchangeAdd(&g_mgJoined, joined);
    outBytes = w;
    outCount = n;
}
bool RewriteChainInner(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes, int& outCount);
bool RewriteChain(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes,
                  int& outCount) {
    const bool r = RewriteChainInner(buf, bytes, count, slot, out, outBytes, outCount);
    if (r) MergeDraws(out, outBytes, outCount);
    if (slot == 3) {
        InterlockedIncrement(&g_mgFrames);
        static ULONGLONG at = 0;
        const ULONGLONG now = GetTickCount64();
        if (now - at >= 10000) {
            at = now;
            const LONG f = InterlockedExchange(&g_mgFrames, 0), p = InterlockedExchange(&g_mgPackets, 0), j = InterlockedExchange(&g_mgJoined, 0);
            if (f && p && InMatch()) Log("merge: commands a frame %.0f, draws joined to the one before %.0f%s", double(p) / f, double(j) / f, g_mgOff ? " (off: noMerge=1)" : "");
            g_mgOff = input::IniPath().empty() ? plat::DefNoMerge() != 0 : GetPrivateProfileIntW(L"debug", L"noMerge", plat::DefNoMerge(), input::IniPath().c_str()) != 0;
        }
    }
    return r;
}
bool RewriteChainInner(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes,
                  int& outCount) {
    static std::vector<uint8_t> mid[4];   // draw thread only, per slot
    static std::vector<uint8_t> hyp[4];   // hyper background rewrite (hyperbg), per slot
    static std::vector<uint8_t> cst[4];   // custom stage layers (customstage), per slot
    if (slot < 0 || slot > 3) return false;
    if (slot == 3) pacing::OnDraw(g_frame);
    if (hyperbg::BlackScreen(slot)) return false;   // the Raging Demon's black screen: the game's own frame, no stage put back
    // character select (Party Edition): sphere colours + disco beams (selfx.h), first; the passes below take its frame
    static std::vector<uint8_t> sel[4];
    int sxb = 0, sxc = 0;
    const bool sx = selfx::Rewrite(buf, bytes, count, slot, sel[slot], sxb, sxc);
    if (sx) { buf = sel[slot].data(); bytes = sxb; count = sxc; }
    static LARGE_INTEGER qf = {};
    if (!qf.QuadPart) QueryPerformanceFrequency(&qf);
    LARGE_INTEGER tc0, tc1, tc2;
    QueryPerformanceCounter(&tc0);
    {   // party.ini [debug] gpuAB=1: cycle the passes off one at a time, 10 s each (gpuab.h; read once a second)
        static ULONGLONG readAt = 0;
        static int on = 0;
        const ULONGLONG now = GetTickCount64();
        if (now - readAt > 1000) {
            readAt = now;
            on = input::IniPath().empty() ? 0 : int(GetPrivateProfileIntW(L"debug", L"gpuAB", 0, input::IniPath().c_str()));
            InterlockedExchange(&gpuab::g_time, input::IniPath().empty() ? 0 : long(GetPrivateProfileIntW(L"debug", L"gpuTime", 0, input::IniPath().c_str())));
            InterlockedExchange(&gpuab::g_cpu, input::IniPath().empty() ? 0 : long(GetPrivateProfileIntW(L"debug", L"passAB", 0, input::IniPath().c_str())));
        }
        InterlockedExchange(&gpuab::g_phase, gpuab::g_cpu == 2 ? long(gpuab::kAbSet2[(now / 5000) % 3])
                                           : gpuab::g_cpu ? long((now / 5000) % gpuab::kAbSet1)
                                           : on ? long((now / 10000) % gpuab::kAbSet1) : -1);
    }
    // hyperbg first, then the custom stage (TheSplitScreenGuy 2026-12-07: with the hyper background off, the custom stage's
    // animations froze through a hyper and jumped after it): hyperbg's "no effect" replays the last stage block
    // from before the hyper - cached raw (the base stage), the custom stage is drawn live on top of it.
    int hb = 0, hc = 0;
    bool h = hyperbg::Rewrite(buf, bytes, count, slot, hyp[slot], hb, hc);
    if (h) { buf = hyp[slot].data(); bytes = hb; count = hc; }
    QueryPerformanceCounter(&tc1);
    int cb = 0, cc = 0;
    const bool cs = !gpuab::Off(gpuab::kNoCustomStage) && customstage::Rewrite(buf, bytes, count, slot, cst[slot], cb, cc);
    if (cs) { buf = cst[slot].data(); bytes = cb; count = cc; }
    stagelight::Frame(buf, bytes, count, InMatch() ? StageNow() : -1);
    QueryPerformanceCounter(&tc2);
    int mb = 0, mc = 0;
    // Performance log (TheSplitScreenGuy 2026-12-04: the snow slowed the game down on the Deck; 2026-12-05: Titan in Hero
    // Clash): every 10 s on the glacier or a custom stage - live frames per second, the worst gap between frames
    // and how many took over 20 ms, the custom stage / hyper bg + lights / shadow / atmos passes' average and worst
    // ms, the commands out of the custom stage, and atmos's breakdown
    LARGE_INTEGER t0, t1, t2;
    QueryPerformanceCounter(&t0);
    // The game's frame holds ~1.5 MB (2026-12-07 Rimeforge: frames past ~1 536 KB froze the picture): the shadows get
    // what is left under 1 450 KB after the stage, minus room for atmos (~30 KB); secondary shadows go first.
    // (2026-12-08: the limit is the renderer's vertex arena; simul::GrowArena raises it, FrameBudget scales with it.)
    shadow::SetBlockBudget(simul::FrameBudget() - bytes - 30 * 1024);
    bool a = !gpuab::Off(gpuab::kNoShadows) && shadow::Rewrite(buf, bytes, count, slot, mid[slot], mb, mc);
    QueryPerformanceCounter(&t1);
    bool b = !gpuab::Off(gpuab::kNoAtmos) && atmos::Rewrite(a ? mid[slot].data() : buf, a ? mb : bytes, a ? mc : count, slot, out, outBytes, outCount);
    QueryPerformanceCounter(&t2);
    // Frame data size (TheSplitScreenGuy 2026-12-07: the picture stops for a moment when Rimeforge's gate shatters while the
    // sound goes on = the glacier's "frame too big" stall, NOTES "Hero Clash freezes on the glacier"): per frame,
    // summed over the slots - after the custom stage, what the shadows add, what atmos adds.
    static long long fbStage = 0, fbShadow = 0, fbAtmos = 0;
    {
        const long long afterCs = bytes, afterSh = a ? mb : afterCs, fin = b ? outBytes : afterSh;
        fbStage += afterCs; fbShadow += afterSh - afterCs; fbAtmos += fin - afterSh;
    }
    {   // the custom stage + hyper bg passes of every slot (a Hero Clash draws through several), summed per frame
        static double accC = 0, accH = 0;
        static int accCmds = 0;
        const double toMs = 1000.0 / double(qf.QuadPart);
        accH += double(tc1.QuadPart - tc0.QuadPart) * toMs; accC += double(tc2.QuadPart - tc1.QuadPart) * toMs;   // (hyperbg runs first now; the lights count with the custom stage)
        if (cs) accCmds += cc;
        static bool anyCs = false;
        anyCs |= cs;
    if (slot == 3) {
        static double sS = 0, sA = 0, mS = 0, mA = 0, sC = 0, mC = 0, sH = 0, mH = 0, gapMax = 0;
        static int nF = 0, nSlow = 0, nCs = 0;
        static long long cmds = 0;
        static ULONGLONG since = 0;
        static LARGE_INTEGER last = {};
        const double ms1 = double(t1.QuadPart - t0.QuadPart) * toMs;
        const double ms2 = double(t2.QuadPart - t1.QuadPart) * toMs;
        sS += ms1; sA += ms2; mS = (std::max)(mS, ms1); mA = (std::max)(mA, ms2); nF++;
        sC += accC; mC = (std::max)(mC, accC); sH += accH; mH = (std::max)(mH, accH); cmds += accCmds;
        if (anyCs) nCs++;
        accC = accH = 0; accCmds = 0; anyCs = false;
        static long long fbMax = 0, fbSum = 0, fbMaxSh = 0, fbMaxAt = 0;
        {
            const long long tot = fbStage + fbShadow + fbAtmos;
            fbSum += tot;
            if (tot > fbMax) { fbMax = tot; fbMaxSh = fbShadow; fbMaxAt = fbAtmos; }
            static int nBig = 0;
            if (tot > 1500000 && nBig < 30) { nBig++; Log("perf: big frame %lld KB (stage %lld, shadows %lld, atmos %lld)", tot / 1024, fbStage / 1024, fbShadow / 1024, fbAtmos / 1024); }
            if (nF == 1) nBig = 0;
            fbStage = fbShadow = fbAtmos = 0;
        }
        if (last.QuadPart) {
            const double gap = double(t2.QuadPart - last.QuadPart) * toMs;
            gapMax = (std::max)(gapMax, gap);
            if (gap > 20.0) nSlow++;
            // each long hitch on its own line, so it lines up with what else the log says happened then
            static int nLogged = 0;
            if (gap > 30.0 && (nCs || StageNow() == 0x07) && nLogged < 20) {
                nLogged++;
                Log("perf: slow frame %.1f ms", gap);
            }
            if (nF == 1) nLogged = 0;
        }
        last = t2;
        const ULONGLONG now = GetTickCount64();
        if (!since) since = now;
        if (now - since >= 10000) {
            if ((StageNow() == 0x07 || nCs) && nF) {
                char brk[320];
                atmos::PerfReport(nF, brk, sizeof(brk));
                Log("perf: %.1f frames/s, worst gap %.1f ms, %d over 20 ms | custom stage %.2f ms avg (%.1f max, %lld cmds/frame), "
                    "hyperbg+lights %.2f (%.1f), shadow %.2f (%.1f), atmos %.2f (%.1f) | %s",
                    nF * 1000.0 / double(now - since), gapMax, nSlow, sC / nF, mC, nCs ? cmds / nCs : 0LL, sH / nF, mH,
                    sS / nF, mS, sA / nF, mA, StageNow() == 0x07 ? brk : "-");
                Log("perf: frame data %lld KB avg, %lld KB max (of it shadows %lld, atmos %lld); secondary shadows left out for size %d", fbSum / nF / 1024, fbMax / 1024, fbMaxSh / 1024, fbMaxAt / 1024, shadow::TakeSecondaryCuts());
                char sd[320];
                shadow::PerfDetail(sd, sizeof(sd));
                Log("perf: shadow detail: %s", sd);
            } else {
                char brk[320];
                atmos::PerfReport(1, brk, sizeof(brk));   // (just resets)
                shadow::PerfDetail(brk, sizeof(brk));     // (same)
            }
            sS = sA = mS = mA = sC = mC = sH = mH = gapMax = 0; nF = nSlow = nCs = 0; cmds = 0; since = now;
            fbMax = fbSum = fbMaxSh = fbMaxAt = 0;
        }
    }
    }
    if (b) return true;
    if (!a) {
        // the custom stage pass ran on hyperbg's output, so it is the newest one: it comes first (TheSplitScreenGuy 2026-12-09:
        // with Insert's vanilla look - no shadow / atmos pass - a hyper showed the Training stage: hyperbg's buffer,
        // without the custom stage, was sent)
        if (cs) { out.swap(cst[slot]); outBytes = cb; outCount = cc; return true; }
        if (h) { out.swap(hyp[slot]); outBytes = hb; outCount = hc; return true; }
        if (sx) { out.swap(sel[slot]); outBytes = sxb; outCount = sxc; return true; }
        return false;
    }
    out.swap(mid[slot]);
    outBytes = mb;
    outCount = mc;
    return true;
}
void SnapshotChain(int slot, bool valid) {
    customstage::TakeSnapshot(slot < 0 || slot > 3 ? 3 : slot, valid);
    hyperbg::TakeSnapshot(slot < 0 || slot > 3 ? 3 : slot, valid);   // first: shadow / atmos ask StageHidden()
    shadow::TakeSnapshot(slot, valid);
    atmos::TakeSnapshot(slot, valid);
}

void OnRender() {
    if (g_queueFrames > 0) { DumpQueue(); g_queueFrames--; }
    if (g_artLog) LogArtQueue();
    sprcap::BeforeRender();
    simul::BeforeRender();
    g_origRender();
    {
        // Sprite shadows (shadow.cpp): the draw-thread rewrite hook goes in once MvC2 renders; each frame the
        // fighters of the state just recorded are handed to it (party mode, in a match only).
        static bool shadowHook = false;
        if (!shadowHook) {
            shadowHook = true;
            bool ok = simul::SetCmdRewrite(&RewriteChain, &SnapshotChain);
            Log("shadow: command rewrite hook %s", ok ? "installed" : "NOT installed");
        }
        SnapshotChain(shadow::kLive, g_mode == Mode::Party && !Online() && InMatch());
        // in-game shaders: which D3D views are fighter tiles (party mode, in a match)
        bool shaderMatch = g_mode == Mode::Party && !Online() && InMatch();
        shaderfx::SetActive(shaderMatch);
        if (shaderMatch) shaderfx::UpdateFighterTiles();
    }
    clash::DrawPanel();   // Hero Clash: bottom player panel
    {
        // Idle capture for animated select previews: point characters while a match runs.
        bool fight = false;
        int point[2] = {-1, -1};
        if (!Online()) {
            for (int s = 0; s < 2; s++) {
                Team t = ReadTeam(s);
                if (!t.valid || t.pointSlot < 0 || t.order[t.pointSlot] != 0) continue;
                fight = true;
                uintptr_t st = Read<uintptr_t>(game::kStatePtr);
                if (st) point[s] = Read<uint8_t>(st + game::kCharRecBase + (s + t.pointSlot * 2) * game::kSideBlockStride + game::kRecCharId);
            }
        }
        // In-match idle capture is off: previews now render straight from the game's sprite data (sprdata).
        (void)fight;
        sprcap::AfterRender(false, point, LogLine);
    }
    // Party features only in party mode (vanilla = the game untouched). Skins: outside party mode the
    // assignments are dropped and Apply puts the game's own graphics back if a fighter still had a skin.
    bool party = g_mode == Mode::Party && !Online();
    if (simul::SelectSplit()) SelectContext(simul::LiveMatch());   // overlays / skins of the live cell
    selfx::SetActive(party && vsel::InSelect());   // select sphere colours + disco beams (Party Edition only)
    selui::SetArcadeCamera(party && ArcadeOn() && ArcadeSelectNow());   // Arcade select: the centred Versus camera
    selui::SetArcadeTeam(party && ArcadeOn() ? ArcadeTeamShown() : 0);
    if (party) selui::Draw();
    else skins::ClearAssignments();
    if (party) simul::AfterRender();   // Simultaneous: player labels of the shown match
    skins::Apply(InMatch());   // skins chosen on the select screen: palettes, pixel edits, redrawn frames
    const bool keysOn = PartySession();   // the mod's keys (F7, F8, F11, Insert) only in a Party Edition session
    const bool devKeys = keysOn && input::DevKeys();   // F7 / F8: testing keys, off for players
    bool f8 = devKeys && (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
    if (f8 && !g_f8Down) {
        // F8 = the game's commands; Shift+F8 = the frame as drawn with sprite shadows; Ctrl+F8 = shadow look.
        bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0, shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        if (ctrl && shift) shadow::RequestMotionLog();   // Ctrl+Shift+F8: stage motion log (shadow.cpp)
        else if (ctrl) shadow::CycleDebug();
        else if (GetAsyncKeyState(VK_SHIFT) & 0x8000) shadow::RequestDump();
        else DumpCommands();
    }
    g_f8Down = f8;
    if (g_hyperDumps > 0) {   // (clash_cmd 'hyperdump N') every 12th frame while a hyper background is up
        static int k = 0, gap = 0;
        uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        const bool up = st && Read<uint8_t>(st + 0x3D50);
        static bool wasUp = false;
        if (up && !wasUp) gap = g_hyperGap;   // the hyper's first frame is dumped
        wasUp = up;
        if (up && ++gap > g_hyperGap) {
            gap = 0;
            wchar_t pth[MAX_PATH];
            swprintf_s(pth, L"%s\\cmds_hyper_%d.txt", partylog::Dir().c_str(), k++);
            DumpCommands(pth);
            g_hyperDumps--;
        }
    }
    bool f7 = devKeys && (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
    if (f7 && !g_f7Down) {
        bool ctrl7 = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0, shift7 = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        if (ctrl7 && shift7) shaderfx::DumpMemoryShaders();   // Ctrl+Shift+F7: the game's shaders from memory
        else if (ctrl7) shaderfx::RequestTrace();             // Ctrl+F7: one frame of D3D11 draws
        else { g_queueFrames = 1; sprcap::RequestDebugCapture(); }
    }
    g_f7Down = f7;
    bool f11 = keysOn && (GetAsyncKeyState(VK_F11) & 0x8000) != 0;
    if (f11 && !g_f11Down && GameFocused()) editsrv::OpenInBrowser();
    g_f11Down = f11;
    // Players 3-6 pause too (future-work item 19): Start pressed alone in a match taps the collection's pause key
    // (F2, through testkeys' pad-bit path) and their Buttons page opens over the menu (assign.cpp). Not while the
    // menu or a page is open (Start there would resume / save), nor right after a page closed.
    {
        static uint32_t prevPad[input::kMaxPlayers] = {};
        static DWORD quietUntil = 0;
        input::PadInfo pads[24];
        const int n = input::Pads(pads, 24);
        const bool busy = selgame::PauseMenuOpen() || assign::ButtonsOpen() || assign::IsOpen();
        if (busy) quietUntil = GetTickCount() + 600;
        for (int i = 0; i < n; i++) {
            const int p = pads[i].player;
            if (p < 2 || p >= input::kMaxPlayers || pads[i].kind == input::kPadKeyboard) continue;
            const uint32_t now = pads[i].pad, down = now & ~prevPad[p];
            prevPad[p] = now;
            if ((down & 0x08) && !(now & 0x01) && g_mode == Mode::Party && !Online() && !simul::Active() && InMatch() && !busy && GetTickCount() > quietUntil) {
                Log("buttons: %dP pressed Start in a match -> pause menu + their Buttons page", p + 1);
                testkeys::Tap(VK_F2, 120);
                assign::OpenButtonsInPause(pads[i].key);
                quietUntil = GetTickCount() + 600;
            }
        }
    }
    // Insert: the vanilla look on / off right away, to show the difference (TheSplitScreenGuy 2026-11-25 for the fighter shaders on
    // the Deck - F2 pauses the game, F1 / F3..F11 are taken, F12 is Steam's screenshot; 2026-11-26: "toggle all visual
    // effects that I can, so I can show off the difference more drastically"). Off = fighter shaders (lighting, rim
    // glow, normal maps), stage atmosphere / lights / weather / petals / special-move light (atmos), our projected and
    // effect shadows (the game's round ones come back) and the Hero Clash stage gap fixes. The Hero Clash camera and
    // everything gameplay stays. Not saved: a restart (or Insert again) brings back the settings in party.ini.
    static bool insDown = false;
    static bool vanilla = false, shadersWere = true;
    // the key (TheSplitScreenGuy 2026-12-19, editor Game settings "Keys"): party.ini [keys] vanillaKey = a Windows key code
    // (default 45 = Insert, 0 = off), read again once a second so a change in the editor applies at once
    static int vk = VK_INSERT;
    static ULONGLONG vkReadAt = 0;
    if (GetTickCount64() - vkReadAt > 1000) {
        vkReadAt = GetTickCount64();
        if (!input::IniPath().empty()) {
            const int v = int(GetPrivateProfileIntW(L"keys", L"vanillaKey", VK_INSERT, input::IniPath().c_str()));
            vk = v >= 0 && v < 256 ? v : VK_INSERT;
        }
    }
    const bool testIns = testkeys::Held(VK_INSERT);   // (test scripts: gamectl keys Insert - always Insert)
    bool ins = keysOn && ((vk > 0 && (GetAsyncKeyState(vk) & 0x8000) != 0) || testIns);
    if (ins && !insDown && (GameFocused() || testIns)) {
        vanilla = !vanilla;
        if (vanilla) { shadersWere = shaderfx::Enabled(); shaderfx::SetEnabled(false); }
        else shaderfx::SetEnabled(shadersWere);
        atmos::SetBypass(vanilla);
        shadow::SetBypass(vanilla);
        Log(vanilla ? "Insert: vanilla look (all visual extras off)" : "Insert: visual extras back on");
    }
    insDown = ins;
}

// (The renderer's vertex arena size, 2026-12-08: patched at process start by the early loader, src\early\early.cpp.)

// Which [debug] render defaults this platform gets (platdefaults.h); party.ini [debug] values override them.
void LogRenderDefaults() {
    const std::wstring ini = input::IniPath();
    auto val = [&](const wchar_t* k, int def) { return ini.empty() ? def : int(GetPrivateProfileIntW(L"debug", k, def, ini.c_str())); };
    Log("render defaults: %s -> noMerge=%d gpuOverlap=%d maskUnbind=%d mrtToggle=%d | in use (party.ini wins): noMerge=%d gpuOverlap=%d maskUnbind=%d mrtToggle=%d",
        plat::OnWine() ? "Wine/Proton (Steam Deck): new paths" : "Windows: new paths (user 2026-12-21; old paths until then)",
        plat::DefNoMerge(), plat::DefGpuOverlap(), plat::DefMaskUnbind(), plat::DefMrtToggle(),
        val(L"noMerge", plat::DefNoMerge()), val(L"gpuOverlap", plat::DefGpuOverlap()),
        val(L"maskUnbind", plat::DefMaskUnbind()), val(L"mrtToggle", plat::DefMrtToggle()));
}

// Background thread: (re)install the step-pointer swap whenever MvC2 is the loaded game.
DWORD WINAPI Watcher(LPVOID) {
    Log("watcher started");
    LogRenderDefaults();
    // In-game shaders: hook D3D11 before the game makes its device, so its shaders are seen (shaderfx.cpp).
    shaderfx::SetLog(LogLine);
    shaderfx::Install();
    StartInput();
    while (!g_stop) {
        __try {
            shaderfx::Install();   // idempotent; hooks D3DCompile once d3dcompiler_43 is loaded
            bool selOk = selgame::TryInstall();   // game-select "Party Edition" choice (once the exe is unpacked)
            static const ULONGLONG selSince = GetTickCount64();
            static bool selTold = false;
            if (!selOk && !selTold && GetTickCount64() - selSince > 60000) { selTold = true; Log("game select: the menu tables aren't what the mod knows after 60 s: this version of the game isn't supported (updated?), Party Edition stays off"); }
            static bool ovlDone = false;
            if (!ovlDone && selOk) ovlDone = menuovl::Install();   // Controllers screen overlay (Present hook)
            static bool tkDone = false;
            if (!tkDone && selOk) tkDone = testkeys::Install();   // test scripts' menu keys without focus (testkeys.h)
            sndrep::Install();       // per-skin character sounds (once the exe is unpacked)
            uint8_t* m = Machine();
            if (m) {
                auto* slot = reinterpret_cast<StepFn*>(m + game::kMachStep);
                int gameId = *reinterpret_cast<int*>(m + game::kMachGameId);
                StepFn cur = *slot;
                // A launch from the collection's menus (offline or online) loads the game afresh: the step
                // pointer is null for ~1.5 s first (seen 2026-11-24 for first and repeat launches). The pause
                // menu's Change Character reboots MvC2 in place: our step goes straight back to MvC2's.
                static bool sawReload = true;
                if (gameId != game::kGameIdMvc2 || !cur) sawReload = true;
                // MvC2 isn't the running game (another game, or being loaded): nothing of a Party Edition session
                // that was quit may stay on - our per-frame hooks, which switch these off, don't run there.
                if (gameId != game::kGameIdMvc2 || !cur) {
                    shaderfx::SetSession(false);
                    input::SetSession(false);
                    shaderfx::SetActive(false);
                    selfx::SetActive(false);
                    music::SetEnabled(false);
                }
                // Another game runs (from Select Game, Casual, Ranked, ...): the Party Edition session is over, so its
                // results screen and pause menu stay the game's own. The next Party Edition launch clears this.
                if (gameId != game::kGameIdMvc2 && cur && !g_sessionVanilla) {
                    InterlockedExchange(&g_sessionVanilla, 1);
                    selgame::SetSessionVanilla(true);
                    Log("another game runs (id %d) -> Party Edition off until its next launch", gameId);
                }
                if (gameId == game::kGameIdMvc2 &&
                    reinterpret_cast<uintptr_t>(cur) == game::kMvc2Step) {
                    g_origStep = cur;
                    // MvC2 just started: only a launch from the offline Select Game screen may run the mod.
                    // Online Play (Casual / Ranked / Custom / High Score Challenge) starts MvC2 without one.
                    // Decided before the step hook goes in, so its first step already sees it.
                    static long seenSerial = 0;
                    long serial = selgame::LaunchSerial();
                    bool fromMenu = serial != seenSerial;
                    seenSerial = serial;
                    // Rematch on the offline Versus results screen restarts MvC2 too: it keeps its session's mode.
                    bool rematch = !fromMenu && g_installed && selgame::OfflineResultsRecently(10000);
                    // In-place reboot (pause menu -> Change Character): the session stays what it was (party
                    // or vanilla); before this, a party session dropped to vanilla here (TheSplitScreenGuy 2026-11-24: Hero
                    // Clash came back as a plain 3 vs 3).
                    bool inPlace = !fromMenu && g_installed && !sawReload;
                    sawReload = false;
                    if (rematch) {
                        Log("MvC2 restarted from the offline Versus results (rematch) -> mode kept");
                        if (selgame::TakeRematchSame()) RematchSameCharacters();
                    } else if (inPlace) {
                        Log("MvC2 rebooted in place (pause menu Change Character) -> session kept (%s)",
                            g_sessionVanilla ? "vanilla" : "party");
                    } else {
                        InterlockedExchange(&g_sessionVanilla, fromMenu ? 0 : 1);
                        selgame::SetSessionVanilla(!fromMenu);
                        if (!fromMenu) Log("MvC2 started without the offline Select Game (online play?) -> vanilla until the next offline launch");
                    }
                    InterlockedExchangePointer(reinterpret_cast<PVOID*>(slot), reinterpret_cast<PVOID>(&OnStep));
                    if (!InterlockedExchange(&g_installed, 1)) Log("installed on MvC2 step (machine %p)", m);
                    else { Log("re-installed (game restarted)"); skins::GameRestarted(); g_gameRestarted = true; }
                    static bool artDone = false;
                    if (!artDone) { artDone = true; InstallTexFill(); if (g_artLog) InstallArtLog(); }
                }
                auto* rslot = reinterpret_cast<StepFn*>(m + game::kMachRender);
                StepFn rcur = *rslot;
                if (gameId == game::kGameIdMvc2 && reinterpret_cast<uintptr_t>(rcur) == game::kMvc2Render) {
                    g_origRender = rcur;
                    simul::SetRender(rcur);
                    InterlockedExchangePointer(reinterpret_cast<PVOID*>(rslot), reinterpret_cast<PVOID>(&OnRender));
                    Log("render hook installed");
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            // Machine not ready yet; try again.
        }
        Sleep(200);
    }
    return 0;
}

void Restore() {
    __try {
        uint8_t* m = Machine();
        if (m && g_origStep) {
            auto* slot = reinterpret_cast<PVOID*>(m + game::kMachStep);
            InterlockedCompareExchangePointer(slot, reinterpret_cast<PVOID>(g_origStep), reinterpret_cast<PVOID>(&OnStep));
        }
        if (m && g_origRender) {
            auto* rslot = reinterpret_cast<PVOID*>(m + game::kMachRender);
            InterlockedCompareExchangePointer(rslot, reinterpret_cast<PVOID>(g_origRender), reinterpret_cast<PVOID>(&OnRender));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

}  // namespace

// ---- frame pacing (pacing.h) ----------------------------------------------------------------------------------
// Deck speed work (2026-12-19, TheSplitScreenGuy: "add as much logging as you would possibly need"): besides the Present timing,
// a sampler thread reads the Steam Deck's own counters through Wine's Z: drive (Linux /sys and /proc; on Windows the
// files don't exist and it stops after a few tries): GPU busy % and clock, the CPU cores' clocks, APU power and
// temperature, and every thread's CPU use in this process (DXVK's own threads by name). In a match it logs a "sys:"
// line every 10 s plus the busiest threads; under [debug] passAB the per-step table gets the same numbers per step.
namespace pacing {
namespace {
uint64_t g_drawStep = 0;   // the game step of the latest main-slot frame drawn (render thread only)
int g_drawsSince = 0;      // main-slot draws since the last Present
double g_inSum = 0, g_inMax = 0;   // ms inside the real Present, this 10 s window (render thread only)
double g_cpuSum = 0;               // the render thread's CPU ms, same window
int g_inN = 0;
double g_lastInside = 0;           // the latest Present's inside ms (for the per-step table)
volatile LONG g_matchNow = 0;      // set by OnPresent: the sampler only samples in a match

// --- sampler (its own thread) ---
constexpr int kSlots = gpuab::kPhases + 1;   // per passAB step; the last slot = no test running
struct Acc { double gpu = 0, clk = 0, cpuMhz = 0, watts = 0, temp = 0; int nGpu = 0, nClk = 0, nCpu = 0, nW = 0, nT = 0; };
Acc g_step[kSlots];   // per step, reset by the table (render thread reads, sampler writes: small races are fine for averages)
Acc g_win;            // this 10 s window
double g_gpuMin = 1e9, g_gpuMax = -1;
SRWLOCK g_accLock = SRWLOCK_INIT;

bool ReadSmall(const char* path, char* buf, DWORD n) {
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    const BOOL ok = ReadFile(h, buf, n - 1, &got, nullptr);
    CloseHandle(h);
    buf[ok ? got : 0] = 0;
    return ok && got;
}
std::string g_hwmon;   // "Z:\sys\class\drm\card0\device\hwmon\hwmonN\" (power, temperature)
void FindHwmon() {
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA("Z:\\sys\\class\\drm\\card0\\device\\hwmon\\hwmon*", &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    g_hwmon = std::string("Z:\\sys\\class\\drm\\card0\\device\\hwmon\\") + fd.cFileName + "\\";
    FindClose(f);
}
struct ThreadCpu { long long ticks; std::string name; };
std::unordered_map<int, ThreadCpu> g_thrLast;
ULONGLONG g_thrAt = 0;
// every thread of this process: /proc/self/task/<tid>/stat (utime + stime, 100 ticks a second) and its name
void LogThreads(ULONGLONG now) {
    std::unordered_map<int, ThreadCpu> cur;
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA("Z:\\proc\\self\\task\\*", &fd);
    if (f == INVALID_HANDLE_VALUE) { Log("sys: threads: can't list Z:\\proc\\self\\task (%lu)", GetLastError()); return; }
    int nDir = 0, nRead = 0;
    do {
        const int tid = atoi(fd.cFileName);
        if (tid <= 0) continue;
        nDir++;
        char p[96], st[600], nm[64];
        sprintf_s(p, "Z:\\proc\\self\\task\\%d\\stat", tid);
        if (!ReadSmall(p, st, sizeof(st))) continue;
        const char* rp = strrchr(st, ')');   // fields after "(name)": state ppid ... utime(14) stime(15)
        if (!rp) continue;
        // q starts at the state (field 3): the value after the k-th space is field 3 + k -> utime (14) k 11, stime (15) k 12
        long long v[16] = {}; int k = 0; const char* q = rp + 2;
        while (*q && k < 12) { if (*q == ' ') { k++; if (k == 11 || k == 12) v[k] = _atoi64(q + 1); } q++; }
        nRead++;
        sprintf_s(p, "Z:\\proc\\self\\task\\%d\\comm", tid);
        if (!ReadSmall(p, nm, sizeof(nm))) strcpy_s(nm, "?");
        for (char* c = nm; *c; c++) if (*c == '\n') *c = 0;
        cur[tid] = {v[11] + v[12], nm};
    } while (FindNextFileA(f, &fd));
    FindClose(f);
    if (g_thrAt && now > g_thrAt) {
        const double secs = double(now - g_thrAt) / 1000.0;
        std::vector<std::pair<double, int>> busy;
        double total = 0;
        for (auto& [tid, tc] : cur) {
            auto it = g_thrLast.find(tid);
            const double pct = it == g_thrLast.end() ? 0.0 : double(tc.ticks - it->second.ticks) / secs;   // ticks/s = % of a core
            total += pct;
            if (pct >= 2.0) busy.push_back({pct, tid});
        }
        std::sort(busy.begin(), busy.end(), [](auto& a, auto& b) { return a.first > b.first; });
        char line[900]; int k = 0;
        for (size_t i = 0; i < busy.size() && i < 12; i++)
            k += sprintf_s(line + k, sizeof(line) - k, "%s%s/%d %.0f%%", i ? ", " : "", cur[busy[i].second].name.c_str(), busy[i].second, busy[i].first);
        Log("sys: threads (%% of one core, 10 s; %d listed, %d read): process total %.0f%% | %s", nDir, nRead, total, k ? line : "-");
    }
    g_thrLast.swap(cur);
    g_thrAt = now;
    // every core's load from /proc/stat (system-wide; a core near 100% = one thread holding everything up)
    static long long lastBusy[16] = {}, lastAll[16] = {};
    static bool have = false;
    char ps[4096];
    if (ReadSmall("Z:\\proc\\stat", ps, sizeof(ps))) {
        char out[400]; int ko = 0;
        const char* s = ps;
        while ((s = strstr(s, "\ncpu")) != nullptr) {
            s++;
            const int c = atoi(s + 3);
            if (c < 0 || c >= 16 || s[3] < '0' || s[3] > '9') continue;
            long long f[8] = {}; const char* q = strchr(s, ' ');
            for (int i = 0; i < 8 && q; i++) { f[i] = _atoi64(q + 1); q = strchr(q + 1, ' '); }
            const long long all = f[0] + f[1] + f[2] + f[3] + f[4] + f[5] + f[6] + f[7], idle = f[3] + f[4];
            if (have && all > lastAll[c])
                ko += sprintf_s(out + ko, sizeof(out) - ko, "%s%d:%.0f%%", ko ? " " : "", c, 100.0 * double((all - idle) - lastBusy[c]) / double(all - lastAll[c]));
            lastBusy[c] = all - idle; lastAll[c] = all;
        }
        if (have) Log("sys: cores busy (10 s): %s", ko ? out : "-");
        have = true;
    } else Log("sys: can't read Z:\\proc\\stat");
}
DWORD WINAPI SamplerThread(void*) {
    int fails = 0;
    FindHwmon();
    ULONGLONG lastLog = GetTickCount64();
    for (;;) {
        Sleep(250);
        if (!g_matchNow) { lastLog = GetTickCount64(); g_thrAt = 0; continue; }
        char b[256];
        double gpu = -1, clk = -1, mhz = 0, watts = -1, temp = -1; int nm = 0;
        if (ReadSmall("Z:\\sys\\class\\drm\\card0\\device\\gpu_busy_percent", b, sizeof(b))) gpu = atof(b);
        else if (++fails > 20) { Log("sys: no Linux counters (not on Proton) - sampler off"); return 0; }
        if (ReadSmall("Z:\\sys\\class\\drm\\card0\\device\\pp_dpm_sclk", b, sizeof(b)))
            if (char* star = strchr(b, '*')) { char* ln = star; while (ln > b && ln[-1] != '\n') ln--; if (char* c = strchr(ln, ':')) clk = atof(c + 1); }
        for (int c = 0; c < 16; c++) {
            char p[96]; sprintf_s(p, "Z:\\sys\\devices\\system\\cpu\\cpu%d\\cpufreq\\scaling_cur_freq", c);
            if (!ReadSmall(p, b, sizeof(b))) break;
            mhz += atof(b) / 1000.0; nm++;
        }
        if (!g_hwmon.empty()) {
            if (ReadSmall((g_hwmon + "power1_average").c_str(), b, sizeof(b)) || ReadSmall((g_hwmon + "power1_input").c_str(), b, sizeof(b)))
                watts = atof(b) / 1e6;
            if (ReadSmall((g_hwmon + "temp1_input").c_str(), b, sizeof(b))) temp = atof(b) / 1000.0;
        }
        const long ph = gpuab::g_cpu ? gpuab::g_phase : -1;
        AcquireSRWLockExclusive(&g_accLock);
        for (Acc* a : {&g_win, &g_step[ph >= 0 && ph < gpuab::kPhases ? ph : gpuab::kPhases]}) {
            if (gpu >= 0) { a->gpu += gpu; a->nGpu++; }
            if (clk >= 0) { a->clk += clk; a->nClk++; }
            if (nm) { a->cpuMhz += mhz / nm; a->nCpu++; }
            if (watts >= 0) { a->watts += watts; a->nW++; }
            if (temp >= 0) { a->temp += temp; a->nT++; }
        }
        if (gpu >= 0) { g_gpuMin = (std::min)(g_gpuMin, gpu); g_gpuMax = (std::max)(g_gpuMax, gpu); }
        ReleaseSRWLockExclusive(&g_accLock);
        const ULONGLONG now = GetTickCount64();
        if (now - lastLog >= 10000) {
            lastLog = now;
            AcquireSRWLockExclusive(&g_accLock);
            const Acc w = g_win; const double mn = g_gpuMin, mx = g_gpuMax;
            g_win = Acc{}; g_gpuMin = 1e9; g_gpuMax = -1;
            ReleaseSRWLockExclusive(&g_accLock);
            auto avg = [](double s, int n) { return n ? s / n : -1.0; };
            Log("sys: GPU busy %.0f%% (%.0f..%.0f), GPU clock %.0f MHz (Deck max 1600), CPU clock %.0f MHz avg of cores, APU power %.1f W, temp %.0f C",
                avg(w.gpu, w.nGpu), mn > 1e8 ? -1.0 : mn, mx, avg(w.clk, w.nClk), avg(w.cpuMhz, w.nCpu), avg(w.watts, w.nW), avg(w.temp, w.nT));
            LogThreads(now);
        }
    }
}
}  // namespace
void OnDraw(uint64_t gameStep) { g_drawStep = gameStep; g_drawsSince++; }
void AfterPresent(double insideMs) {
    g_lastInside = insideMs;
    if (!InMatch()) return;
    g_inSum += insideMs; g_inN++;
    if (insideMs > g_inMax) g_inMax = insideMs;
}
void OnPresent() {
    static LARGE_INTEGER qf = {}, last = {};
    if (!qf.QuadPart) QueryPerformanceFrequency(&qf);
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    static double worst = 0;
    static int n = 0, o20 = 0, o25 = 0, adv[5] = {}, dps[3] = {};
    static uint64_t shownStep = 0;
    static ULONGLONG since = 0;
    const bool match = InMatch();
    InterlockedExchange(&g_matchNow, match ? 1 : 0);
    static bool samplerStarted = false;
    if (!samplerStarted) { samplerStarted = true; if (HANDLE th = CreateThread(nullptr, 0, &SamplerThread, nullptr, 0, nullptr)) CloseHandle(th); }
    // the render thread's own CPU time (TheSplitScreenGuy + kernel) since the last Present: near the frame time = CPU-bound,
    // well under it = the thread waits (GPU / DXVK). Wine reads /proc, 10 ms ticks: fine as an average.
    static ULONGLONG lastCpu = 0;
    double cpuMs = 0;
    {
        FILETIME a, b, k0, u0;
        if (GetThreadTimes(GetCurrentThread(), &a, &b, &k0, &u0)) {
            const ULONGLONG t100 = (ULONGLONG(k0.dwHighDateTime) << 32 | k0.dwLowDateTime) + (ULONGLONG(u0.dwHighDateTime) << 32 | u0.dwLowDateTime);
            if (lastCpu) cpuMs = double(t100 - lastCpu) / 10000.0;
            lastCpu = t100;
        }
    }
    if (last.QuadPart && match) {
        const double ms = double(now.QuadPart - last.QuadPart) * 1000.0 / double(qf.QuadPart);
        worst = (std::max)(worst, ms); n++;
        if (ms > 20.0) o20++;
        if (ms > 25.0) o25++;
        g_cpuSum += cpuMs;
        // [debug] passAB=1: per step - frame ms, the render thread's CPU ms, ms inside Present, and the sampler's
        // GPU busy / clock, CPU clock, power; a table each full cycle
        static double abMs[gpuab::kPhases] = {}, abCpu[gpuab::kPhases] = {}, abIn[gpuab::kPhases] = {};
        static int abN[gpuab::kPhases] = {}; static long lastPh = -1;
        const long ph = gpuab::g_cpu ? gpuab::g_phase : -1;
        if (ph >= 0 && ph < gpuab::kPhases && ph == lastPh) {   // (the first frame of a phase still drew the last one)
            abMs[ph] += ms; abN[ph]++; abCpu[ph] += cpuMs; abIn[ph] += g_lastInside;
        }
        if (ph == 0 && lastPh > 0) {   // a new cycle starts: the last one's table
            AcquireSRWLockExclusive(&g_accLock);
            Acc st[kSlots]; for (int p = 0; p < kSlots; p++) { st[p] = g_step[p]; g_step[p] = Acc{}; }
            ReleaseSRWLockExclusive(&g_accLock);
            auto avg = [](double s, int c) { return c ? s / c : -1.0; };
            Log("pass A/B: per step - frame ms / render-thread CPU ms / ms inside Present / GPU busy %% / GPU MHz / CPU MHz / APU W (frames):");
            for (int p = 0; p < gpuab::kPhases; p++)
                if (abN[p]) {
                    double ht[6] = {-1, -1, -1, -1, -1, -1};
                    shaderfx::TakeHookTimes(p, ht);
                    Log("pass A/B:   %-36s %6.2f ms  cpu %5.2f  present %5.2f  gpu %3.0f%%  %4.0f MHz  cpu %4.0f MHz  %4.1f W  (%d) | hooks: rim %.2f, swap in %.2f, our draws %.2f, other draws %.2f, swap out %.2f | GPU-wait calls %.2f",
                        gpuab::Name(p), abMs[p] / abN[p], abCpu[p] / abN[p], abIn[p] / abN[p], avg(st[p].gpu, st[p].nGpu), avg(st[p].clk, st[p].nClk),
                        avg(st[p].cpuMhz, st[p].nCpu), avg(st[p].watts, st[p].nW), abN[p], ht[0], ht[1], ht[2], ht[3], ht[4], ht[5]);
                }
            for (int p = 0; p < gpuab::kPhases; p++) { abMs[p] = abCpu[p] = abIn[p] = 0; abN[p] = 0; }
        }
        lastPh = ph;
        if (shownStep && g_drawStep >= shownStep) adv[(std::min)(4, int(g_drawStep - shownStep))]++;
        dps[(std::min)(2, g_drawsSince)]++;
    }
    shownStep = g_drawStep; g_drawsSince = 0; last = now;
    const ULONGLONG t = GetTickCount64();
    if (!since) since = t;
    if (t - since >= 10000) {
        if (n) Log("pacing: %d presents in %.1f s, worst gap %.1f ms, %d over 20 ms, %d over 25 ms | shown frames: same game frame again %d, +1 %d, +2 %d, +3 %d, +4.. %d | stage draws per present 0:%d 1:%d 2+:%d",
                   n, double(t - since) / 1000.0, worst, o20, o25, adv[0], adv[1], adv[2], adv[3], adv[4], dps[0], dps[1], dps[2]);
        if (n && g_inN) {   // where a frame's time goes: inside Present (GPU / vsync wait) vs the render thread's own work
            const double per = double(t - since) / n;
            Log("pacing: frame %.2f ms = inside Present %.2f avg (%.1f max) + render thread outside Present %.2f | render thread CPU time %.2f ms a frame",
                per, g_inSum / g_inN, g_inMax, per - g_inSum / g_inN, g_cpuSum / n);
        }
        g_inSum = g_inMax = 0; g_inN = 0; g_cpuSum = 0;
        worst = 0; n = o20 = o25 = 0; for (int& a : adv) a = 0; for (int& d : dps) d = 0; since = t;
    }
}
}  // namespace pacing

// Crash logger (debug aid): an access violation at a non-readable address that no handler of ours
// expects is logged with the faulting RIP and the exe return addresses found on the stack. Only the
// first few are logged; the game's own handling continues unchanged.
volatile LONG g_crashLogs = 0;
LONG CALLBACK CrashLogger(EXCEPTION_POINTERS* ep) {
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t rip = ep->ContextRecord->Rip;
    uintptr_t addr = ep->ExceptionRecord->NumberParameters > 1 ? ep->ExceptionRecord->ExceptionInformation[1] : 0;
    // Our own probing (__try around game memory) faults inside our DLL: skip those.
    HMODULE m = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(rip), &m) && m == g_self) return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&g_crashLogs) > 4) return EXCEPTION_CONTINUE_SEARCH;
    char b[700]; int w = 0;
    w += _snprintf_s(b, sizeof(b), _TRUNCATE, "CRASH? AV rip %p addr %p rsp %p | exe return addrs:",
                     (void*)rip, (void*)addr, (void*)ep->ContextRecord->Rsp);
    auto* sp = reinterpret_cast<uintptr_t*>(ep->ContextRecord->Rsp);
    int found = 0;
    for (int i = 0; i < 512 && found < 14; i++) {
        uintptr_t v;
        __try { v = sp[i]; } __except (EXCEPTION_EXECUTE_HANDLER) { break; }
        if (v >= 0x140001000 && v < 0x1408DB000) { w += _snprintf_s(b + w, sizeof(b) - w, _TRUNCATE, " %llX", (unsigned long long)v); found++; }
    }
    Log("%s", b);
    return EXCEPTION_CONTINUE_SEARCH;
}

// Abyss 3 (char 0x1A) under player control (2026-12-14): ~2 s into a match one of its effect objects calls
// FUN_1406197A0 with a null object (that object's +0xA0, set up only in the boss fight). The helper only
// updates that object and its callers ignore the result, so a null call is skipped like an immediate return
// (no code bytes are patched: the exe checks its own code). Logged a few times.
volatile LONG g_abyssSkips = 0;
LONG CALLBACK NullObjGuard(EXCEPTION_POINTERS* ep) {
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* c = ep->ContextRecord;
    // Abyss 3 tagged in (2026-12-14): FUN_14063BAB0 reads a per-frame x-offset byte stream at object +0x2D0, which
    // only the boss fight sets up; null = no stream -> the function's own "stream ended" exit (0x14063BC2D).
    const bool stream = (c->Rip == 0x14063BAFD || c->Rip == 0x14063BBA9 || c->Rip == 0x14063BBF5) && c->Rcx == 0;
    // Any Abyss (2026-12-28, release audit): the universal move of action 0x22 calls entry +0x78 of the hero's move table, which the
    // bosses don't have (null: crash on a plain forward + LP + HP). Its first call (return 14063EB41) becomes the game's own "the move
    // is over, back to neutral" (FUN_140637470, same argument); its second, a tail jump, is skipped.
    bool noMove = false;
    if (c->Rip == 0 && c->Rcx) {
        __try { const auto* h = reinterpret_cast<const uint8_t*>(c->Rcx); noMove = h[1] >= 0x18 && h[1] <= 0x1A && h[0x280] == 0x22; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if ((c->Rip != 0x1406197A0 || c->Rcx != 0) && !stream && !noMove) return EXCEPTION_CONTINUE_SEARCH;
    // Party Edition only, and only with a player-picked Abyss (the arcade boss fight sets that object up anyway).
    if (g_mode != Mode::Party || Online() || !(vsel::BossPicked(0) || vsel::BossPicked(1))) return EXCEPTION_CONTINUE_SEARCH;
    if (stream) {
        c->Rip = 0x14063BC2D;
        if (InterlockedIncrement(&g_abyssSkips) <= 6) Log("abyss: null motion stream skipped (rip 14063BBF5 path)");
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    uintptr_t ret;
    __try { ret = *reinterpret_cast<uintptr_t*>(c->Rsp); } __except (EXCEPTION_EXECUTE_HANDLER) { return EXCEPTION_CONTINUE_SEARCH; }
    if (noMove && ret == 0x14063EB41) {   // (the return address stays on the stack for it)
        c->Rip = 0x140637470;
        if (InterlockedIncrement(&g_abyssSkips) <= 6) Log("abyss: a move he doesn't have (action 22), back to neutral");
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    c->Rip = ret;
    c->Rsp += 8;
    c->Rax = 0;
    if (InterlockedIncrement(&g_abyssSkips) <= 3) Log("abyss: null effect object call skipped (caller %llX)", (unsigned long long)ret);
    return EXCEPTION_CONTINUE_EXECUTION;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        g_self = inst;
        Log("==== MvC2 Party Mode loaded (pid %lu) ====", GetCurrentProcessId());
        g_thread = CreateThread(nullptr, 0, Watcher, nullptr, 0, nullptr);
        AddVectoredExceptionHandler(0, CrashLogger);   // last in line: only logs, never handles
        AddVectoredExceptionHandler(1, NullObjGuard);  // first in line: Abyss 3's null effect object
    } else if (reason == DLL_PROCESS_DETACH) {
        g_stop = 1;
        Restore();
        // input::Stop() is not called here: waiting on threads inside DllMain can deadlock, and the
        // process is exiting anyway.
        Log("==== unloaded ====");
        {   // the queued lines, written here (the writer thread may already be gone)
            std::string rest;
            AcquireSRWLockExclusive(&g_logQLock);
            rest.swap(g_logQ);
            ReleaseSRWLockExclusive(&g_logQLock);
            if (!rest.empty()) LogWriteNow(rest);
        }
    }
    return TRUE;
}

// The Hero Clash camera's x for the stage's "camera" triggers (customstage.cpp RunTriggers; TheSplitScreenGuy 2026-12-11)
float PartyStageCamX() { return clash::g_camX; }
// A custom stage's breaking floor (customstage RunFloorBreak, 2026-12-13): every living hero lifted by `lift` (y = rec
// +0x54; MvC2 turns a standing hero into its own fall with gravity, falltest.ps1) - only with the Hero Clash camera,
// which then rides the fall (PartySetFallCam).
// Moving platforms and boxes ("boxesMove", TheSplitScreenGuy 2026-12-27: "the kind that also move the hero when they're on them"),
// before the new places are set: a hero standing on one (its floor is that surface) goes the same way, floor included.
void PartyMoveFloors(const float* od, int nOld, const float* nd, int nNew) {
    using namespace clash;
    memset(g_platD, 0, sizeof(g_platD)); memset(g_carry, 0, sizeof(g_carry));
    memcpy(g_platD, nd, sizeof(float) * 2 * size_t((std::min)(nNew, 80)));
    bool any = false;
    for (int p = 0; p < 2 * nOld; p++) any |= od[p] != 0.f;
    if (!any || !g_ffa || !selgame::HeroClash() || !InMatch()) return;
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        for (int i = 0; st && i < 6; i++) {
            const uintptr_t r = Rec(st, i);
            const auto* b = reinterpret_cast<const uint8_t*>(r);
            if (!b[0] || b[5] == 2 || !g_platOwn[i]) continue;
            float& x = *reinterpret_cast<float*>(r + 0x50);
            float& y = *reinterpret_cast<float*>(r + 0x54);
            float& fl = *reinterpret_cast<float*>(r + 0x574);
            if (std::fabs(y - fl) > 1.01f && !g_airSink[i]) continue;
            if (Read<float>(r + 0x7C) > 0.f) continue;   // (jumping off)
            for (int p = 0; p < nOld && p < g_platN; p++) {
                if ((od[2 * p] == 0.f && od[2 * p + 1] == 0.f) || p == g_holoP || p == g_platDrop[i]) continue;
                if (x < g_plat[3 * p] - 1.f || x > g_plat[3 * p + 1] + 1.f || std::fabs(PlatY(p, x) - fl) > 1.f) continue;
                x += od[2 * p]; y += od[2 * p + 1]; fl += od[2 * p + 1];
                if (g_platLand[i]) g_platLandY[i] += od[2 * p + 1];
                g_carry[2 * i] = od[2 * p]; g_carry[2 * i + 1] = od[2 * p + 1];
                static int logged = 0; static int on[6] = {-1, -1, -1, -1, -1, -1};
                if (on[i] != p && logged++ < 30) Log("clash: rec%d (ch %02X) rides floor %d at %.0f, %.0f (moving %.1f, %.1f a frame)", i, b[1], p + 1, x, y, od[2 * p], od[2 * p + 1]);
                on[i] = p;
                break;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
void PartySetPlatforms(const float* p, int n) {
    n = n < 0 ? 0 : n > 16 ? 16 : n;
    if (n) memcpy(clash::g_plat, p, sizeof(float) * 3 * size_t(n));
    if (n != clash::g_platDropN) for (int& d : clash::g_platDrop) d = -1;
    for (int i = 0; i < n; i++) clash::g_platSl[i] = 0.f;
    clash::g_platN = clash::g_platDropN = n;   // (Hero Clash only, TheSplitScreenGuy 2026-12-13: clash::PlatformFloor from the fighter-frame hook)
}
void PartySetSticky(const uint8_t* plat, int np, const uint8_t* box, int nb, const uint8_t* kill, int nk) {
    memset(clash::g_platSticky, 0, sizeof(clash::g_platSticky));
    memset(clash::g_killSticky, 0, sizeof(clash::g_killSticky));
    clash::g_sticky = false;
    for (int i = 0; i < np && i < 16; i++) clash::g_sticky |= ((clash::g_platSticky[i] = plat[i]) & 1) != 0;
    for (int i = 0; i < nb && i < 64; i++) clash::g_sticky |= (clash::g_platSticky[clash::g_platDropN + i] = box[i]) != 0;
    for (int i = 0; i < nk && i < 64; i++) clash::g_sticky |= (clash::g_killSticky[i] = kill[i]) != 0;
}
void PartySetHurts(const float* h, int n) {
    n = n < 0 ? 0 : n > 64 ? 64 : n;
    for (int i = 0; i < n; i++) {   // (a jump of over 400 = its loop began again, or another box)
        const float v = i < clash::g_hurtN ? (h[8 * i] + h[8 * i + 1] - clash::g_hurt[8 * i] - clash::g_hurt[8 * i + 1]) * 0.5f : 0.f;
        // (two game steps right after each other - a slow frame before - and it seems to stand still: its last speed for up to 6 steps.
        // Redeye Skyway's drift threw a hero back the way the car came, 2026-12-27)
        static int kept[64] = {};
        const float was = clash::g_hurtV[i];
        if (i < clash::g_hurtN && std::fabs(v) < 3.f && std::fabs(was) > 3.f && kept[i] < 6) { kept[i]++; continue; }
        kept[i] = 0;
        clash::g_hurtV[i] = std::fabs(v) < 400.f ? v : 0.f;
    }
    if (n) memcpy(clash::g_hurt, h, sizeof(float) * 8 * size_t(n));
    clash::g_hurtN = n;
}
void PartySetKills(const float* k, int n, bool noFloor) {
    n = n < 0 ? 0 : n > 64 ? 64 : n;
    if (n) memcpy(clash::g_kill, k, sizeof(float) * 5 * size_t(n));
    const bool turned = noFloor != clash::g_noFloor;
    clash::g_killN = n; clash::g_noFloor = noFloor;
    if (turned && clash::g_spawnN) clash::g_spawnN = customstage::MatchSpawns(clash::g_spawn, 32);   // ("noFloorFrom": the next floor's points, the camera reads their height)
}
// Solid boxes (clash::HoldSolids, 2026-12-26), right after PartySetPlatforms: their tops are floors after the platforms.
void PartySetSolids(const float* b, int n) {
    n = n < 0 ? 0 : n > 64 ? 64 : n;
    if (n) memcpy(clash::g_box, b, sizeof(float) * 5 * size_t(n));
    clash::g_boxN = n;
    for (int i = 0; i < n; i++) { float* q = clash::g_plat + 3 * clash::g_platN++; clash::g_platSl[clash::g_platN - 1] = b[5 * i + 4]; q[0] = b[5 * i]; q[1] = b[5 * i + 1]; q[2] = b[5 * i + 3]; }
}
void PartySetLeaving(const uint8_t* go, int n) {
    n = n < 0 ? 0 : n > 80 ? 80 : n;
    bool any = false;
    for (int i = 0; i < 81; i++) { clash::g_platGo[i] = i < n ? go[i] : 0; any = any || clash::g_platGo[i]; }
    clash::g_anyGo = any;
}
// The Danger Room's hologram floor, every frame after the stage's boxes were set. switched: the room shows another stage from now on.
void PartyHoloApply(bool switched, bool stage) {
    using namespace clash;
    g_holoP = -1;
    const bool ok = stage && g_ffa && selgame::HeroClash() && !selgame::ArcadeLaunch() && FightPhase();
    LARGE_INTEGER c, f; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f);
    const double now = double(c.QuadPart) * 1000.0 / double(f.QuadPart);
    __try {
        const uintptr_t st = Read<uintptr_t>(game::kStatePtr);
        // The match's first stage: its gaps came after the heroes got their places (2026-12-27: four of six fell in at once). They
        // stand on an unseen floor during the intros; is there nothing under one when the fight starts, the hologram comes then.
        static bool was = false;
        const bool began = ok && !was;
        was = ok;
        if (!ok && st && stage && g_ffa && selgame::HeroClash() && !selgame::ArcadeLaunch() && InMatch() && Read<uint8_t>(st + 0x324E0) < 4 &&
            customstage::DangerRoomActive() && (g_noFloor || g_killN) && g_platN < 81) {
            float y = 0.f; bool any = false;
            for (int i = 0; i < 6; i++) if (g_introY[i] > kPit) { y = any ? (std::min)(y, g_introY[i]) : g_introY[i]; any = true; }
            g_holoP = g_platN++;
            float* q = g_plat + 3 * g_holoP;
            q[0] = -6000.f; q[1] = 6000.f; q[2] = y; g_platSl[g_holoP] = 0.f; g_platSticky[g_holoP] = 0;
            g_holoT = -1.0;
            customstage::HoloFloorShow(0.f, nullptr, 0, 0.f);
            return;
        }
        if (began && st && !switched && customstage::DangerRoomActive()) {
            g_holoReal = true;
            for (int i = 0; i < 6; i++) if (const uintptr_t r = Rec(st, i); Read<uint8_t>(r)) switched |= Support(Read<float>(r + 0x50), Read<float>(r + 0x54) + 40.f) <= kPit;
            g_holoReal = false;
        }
        if (switched && ok && st) {
            g_spawnN = customstage::MatchSpawns(g_spawn, 32);   // (the new stage's; its deck's height for the camera)
            g_holoTo = 0.f;
            if (g_noFloor) {
                float deck = 1e9f;
                for (int i = 0; i < g_spawnN; i++) deck = (std::min)(deck, g_spawn[2 * i + 1]);
                if (deck > 1e8f) for (int q = 0; q < g_platN; q++) deck = (std::min)(deck, g_plat[3 * q + 2]);
                if (deck < 1e8f) g_holoTo = deck;
            }
            float low = 1e9f;
            for (int i = 0; i < 6; i++) if (const uintptr_t r = Rec(st, i); Read<uint8_t>(r) && Read<uint16_t>(r + game::kCharHealth)) low = (std::min)(low, Read<float>(r + 0x54));
            g_holoFrom = (std::min)(g_holoTo, (std::max)(-200.f, low));
            g_holoSpans = 0;
            {
                g_holoReal = true;   // (no RealGround in here: __try)
                bool in = false;
                for (float x = -2600.f; x <= 2600.f; x += 10.f) {
                    const bool gap = x < 2600.f && Support(x, g_holoTo + 30.f) <= kPit;
                    if (gap && !in && g_holoSpans < 32) { g_holoSpan[2 * g_holoSpans] = x; in = true; }
                    else if (!gap && in) { g_holoSpan[2 * g_holoSpans++ + 1] = x; in = false; }
                }
                g_holoReal = false;
            }
            if (g_holoSpans || g_boxN || g_killN || g_hurtN) {
                g_holoT = 0.0; g_holoLast = now; g_holoSettle = true;
                Log("clash: Danger Room switch: hologram floor %.0f -> %.0f, %d gap(s), %d box(es)", g_holoFrom, g_holoTo, g_holoSpans, g_boxN);
            } else g_holoT = -1.0;
        }
        if (g_holoT >= 0.0) {
            const double dt = now - g_holoLast;
            g_holoLast = now;
            if (st && (!Read<uint8_t>(st + 0x324E6) || (g_holoT < kHoloRise && g_holoFrom < g_holoTo - 1.f))) g_holoT += (std::min)(dt, 50.0);
            if (!ok || g_holoT >= kHoloAll) { if (ok && g_holoSpans) Log("clash: hologram floor gone"); g_holoT = -1.0; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_holoT = -1.0; g_holoReal = false; }
    if (g_holoT < 0.0) { customstage::HoloFloorShow(0.f, nullptr, 0, 0.f); return; }
    const bool rising = g_holoT < kHoloRise && g_holoFrom < g_holoTo - 1.f;
    const float k = rising ? float(g_holoT / kHoloRise) : 1.f;
    g_holoY = g_holoFrom + (g_holoTo - g_holoFrom) * k * k * (3.f - 2.f * k);
    if (rising) { g_boxN = 0; g_platN = g_platDropN; g_holoSettle = true; }   // (up through the deck)
    g_hurtN = 0;
    if (g_holoSpans && g_platN < 81) {
        g_holoP = g_platN++;
        float* q = g_plat + 3 * g_holoP;
        q[0] = -6000.f; q[1] = 6000.f; q[2] = g_holoY; g_platSl[g_holoP] = 0.f; g_platSticky[g_holoP] = 0;
    }
    static const float all[2] = {-2600.f, 2600.f};
    if (rising && g_holoSpans) customstage::HoloFloorShow(g_holoY, all, 1, float(kHoloAll - g_holoT));   // (the lift: all of it)
    else customstage::HoloFloorShow(g_holoY, g_holoSpan, g_holoSpans, float(kHoloAll - g_holoT));
}
// A regular match on a custom stage: the camera held inside the stage's Hero Clash limits (TheSplitScreenGuy 2026-12-21: first
// "limited by the max width", then "clamp the regular camera by the stage end instead"). The game's stage walls
// S+0x69A0 / 69A4 (base stages +-1280; its camera target is held 320 inside them - camera x -960 at the -1280 wall -
// and the fighters inside the screen) pulled in to the stage's ends as Hero Clash uses them:
//  - "stageWidth" wider than the widest view (Hero Clash pans): stageCenter -/+ stageWidth / 2 (the editor's red lines);
//  - else "maxWidth" under 1920: -/+ maxWidth / 2 around x 0 (the cyan box);
//  - else (none, or 1920 = the editor's "no limit", stored by ~50 stages): the game's own walls.
// Never wider than the match's own walls. Called every frame by customstage (normal match slot) with the applied
// stage's values (all 0 = none): the walls the match started with come back when a stage without limits takes over
// (Danger Room) and are forgotten between matches (the game sets them per stage).
void PartyRegularWalls(float mw, float sw, float sc) {
    static bool set = false;
    static float origLo = 0.f, origHi = 0.f;
    if (!InMatch()) { set = false; return; }
    if (g_mode != Mode::Party || Online() || clash::Enabled()) return;
    __try {
        const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (!st) return;
        float& lo = *reinterpret_cast<float*>(st + 0x69A0);
        float& hi = *reinterpret_cast<float*>(st + 0x69A4);
        const float view = mw >= 640.f && mw < 1920.f ? mw : 1920.f;   // Hero Clash's widest view (StageLimits)
        float wlo = 0.f, whi = 0.f;
        const char* why = nullptr;
        if (sw > view + 1.f) { wlo = sc - sw * 0.5f; whi = sc + sw * 0.5f; why = "Stage width"; }
        else if (view < 1920.f) { wlo = -view * 0.5f; whi = view * 0.5f; why = "Max width"; }
        if (!why) {   // no limits: the match's own walls back
            if (set) { lo = origLo; hi = origHi; set = false; Log("regular camera: stage walls back to %.0f..%.0f", lo, hi); }
            return;
        }
        if (!set) {
            if (!(lo < -320.f && hi > 320.f && lo > -10000.f && hi < 10000.f)) return;   // not a fight's walls yet
            origLo = lo; origHi = hi; set = true;
        }
        float nlo = origLo > wlo ? origLo : wlo, nhi = origHi < whi ? origHi : whi;
        if (nhi - nlo < 640.f) { nlo = origLo; nhi = origHi; }   // (less than one screen left: keep the game's)
        if (lo != nlo || hi != nhi) {
            lo = nlo; hi = nhi;
            Log("regular camera: stage walls %.0f..%.0f (the stage's %s; Max width %.0f, Stage width %.0f, centre %.0f; the match's own %.0f..%.0f)",
                nlo, nhi, why, mw, sw, sc, origLo, origHi);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// A fall onto a floor without ground ("noFloorFrom", 2026-12-27): the height a hero at x, y comes down to - the box under it, over
// a gap the deck's usual height (PartyFallDrive moves it over solid ground on the way). 0 = ordinary ground.
float g_fallDeck = 0.f;
void PartyFallDeck(float y) { g_fallDeck = y; }
float PartyFallGround(float x, float y) {
    if (!clash::g_noFloor) return 0.f;
    const float g = clash::Support(x, y);
    return g > clash::kPit ? g : g_fallDeck;
}
bool PartyFloorLift(float lift) {
    // Regular match (TheSplitScreenGuy 2026-12-16): the camera-update hook alone; the game's camera height is held from here on
    // (clash::RegFallCam) and rides the fall like the Hero Clash camera.
    const bool regular = !clash::g_dynCam;
    if (!regular && clash::g_camY == 9999.f) return false;
    if (regular && (g_mode != Mode::Party || Online() || !clash::InstallCamHook())) return false;
    __try {
        const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (!st) return false;
        if (regular) {
            auto F = [st](uintptr_t off) { return *reinterpret_cast<float*>(st + off); };
            clash::Fall().y = F(0x6918); clash::Fall().lookY = F(0x6960); clash::Fall().top = F(0x6998); clash::Fall().bot = F(0x699C);
            clash::Fall().cam = lift;
            clash::Fall().reg = true;
            clash::RegFallCam();
        }
        using ActFn = void (*)(uintptr_t, uint8_t);
        for (int i = 0; i < 6; i++) {
            const uintptr_t r = clash::Rec(st, i);
            if (!*reinterpret_cast<uint8_t*>(r) || *reinterpret_cast<uint16_t*>(r + game::kCharHealth) == 0) continue;
            const bool grounded = *reinterpret_cast<float*>(r + 0x54) - (clash::g_noFloor ? *reinterpret_cast<float*>(r + 0x574) : 0.f) < 1.f && *reinterpret_cast<uint8_t*>(r + 6) == 0;
            *reinterpret_cast<float*>(r + 0x54) += lift;
            // (a standing hero only notices it is in the air when its idle loop ends - up to ~0.8 s of hovering in
            // floortest.ps1): straight into the game's own fall, action 03 (what MvC2 chose itself in falltest.ps1)
            // (2026-12-13: the action alone left some hanging; the game's own switch also sets +0x06 = 1 (in the air),
            // gravity +0x88 = -0.8036 (BF4DB6DB) and bit 0x20 of +0x260 - record diff, falltest dumps)
            // (TheSplitScreenGuy 2026-12-17, Steelrise: a hero on the ground in an attack / hit / knockdown kept that pose, hanging up
            // there until its move ended - a loss of control. Every grounded hero now falls the same way: its move is
            // ended (+0x05 = 0, as the game's own neutral entry) and it takes the fall. Not a hero in a throw (the
            // break waits for throws, RunFloorBreak) and not a regular match's assist (+0x569 order != 0: its own script
            // takes it off the screen) - those keep their move.)
            uint8_t& s5 = *reinterpret_cast<uint8_t*>(r + 5);
            const bool assist = !clash::g_dynCam && *reinterpret_cast<uint8_t*>(r + 0x569) != 0;
            const bool thrower = s5 == 1 && *reinterpret_cast<uint8_t*>(r + 0x280) == 0x1E;
            // (TheSplitScreenGuy 2026-12-20: Abyss 3 stayed up in the sky at a break) the Abyss forms have no fall of their own: lifted,
            // their move code never brings them down. Their move is left alone; PartyFallDrive moves them down itself.
            if (vsel::IsBoss(*reinterpret_cast<uint8_t*>(r + 1))) continue;
            if (grounded && (s5 == 1 || s5 == 3) && !assist && !thrower && !*reinterpret_cast<uint8_t*>(r + 0x310)) s5 = 0;
            if (s5 == 0) {
                *reinterpret_cast<uint8_t*>(r + 6) = 1;
                *reinterpret_cast<uint32_t*>(r + 0x88) = 0xBF4DB6DBu;
                *reinterpret_cast<float*>(r + 0x7C) = 0.f;
                *reinterpret_cast<uint8_t*>(r + 0x260) |= 0x20;
                reinterpret_cast<ActFn>(0x140635AD0)(r, 3);
                // (TheSplitScreenGuy 2026-12-17: "force the standing characters into the falling pose") the fall action keeps the
                // animation the hero had (standing / its attack: jumptrace showed group 0 / 21 on the way down); a
                // hero's own jump shows group 1 anim 0 (neutral jump, jumptrace). FUN_1406120C0(rec, group, anim)
                // only points the record's animation at that script (+0x1A0 / +0x1A1 / +0x198 / +0x184..: data,
                // Ghidra) - started only when the character's table really has it.
                const uintptr_t base = *reinterpret_cast<uintptr_t*>(r + 0x1C0);
                if (base) {
                    const uint32_t gofs = *reinterpret_cast<uint32_t*>(base + *reinterpret_cast<uint16_t*>(r + 0x176) + 1 * 4);
                    const uint32_t sofs = gofs && gofs < 0x400000 ? *reinterpret_cast<uint32_t*>(base + gofs) : 0;
                    if (sofs && sofs < 0x400000)
                        reinterpret_cast<uint64_t (*)(uintptr_t, uint8_t, uint8_t)>(0x1406120C0)(r, 1, 0);
                }
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("regcam: PartyFloorLift faulted");
        clash::Fall().reg = false;
        return false;
    }
}
// A breaking floor's fall, slower (TheSplitScreenGuy 2026-12-13: "the falling seems too fast ... any way for us to slow it down a
// bit"): every frame of the fall, a hero's gravity (record +0x88, a float per frame; MvC2's own fall is -0.8036) is
// held at its own value x k. A value the game put there itself (a new move) becomes the new own value. k <= 0 (the
// landing) puts back the own value wherever ours is still there. Data only: no game code is changed.
void PartyFallGravity(float k) {
    static float owns[4][6], ourss[4][6];   // (per Simultaneous match)
    static bool haves[4][6];
    const int key = clash::FallKey();
    float (&own)[6] = owns[key], (&ours)[6] = ourss[key];
    bool (&have)[6] = haves[key];
    __try {
        const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (!st) return;
        for (int i = 0; i < 6; i++) {
            const uintptr_t r = clash::Rec(st, i);
            float& g = *reinterpret_cast<float*>(r + 0x88);
            if (k <= 0.f) {
                if (have[i] && g == ours[i]) g = own[i];
                have[i] = false;
                continue;
            }
            if (!*reinterpret_cast<uint8_t*>(r)) { have[i] = false; continue; }
            if (!have[i] || g != ours[i]) { own[i] = g; have[i] = true; }
            if (own[i] < 0.f && *reinterpret_cast<uint8_t*>(r + 6)) { ours[i] = own[i] * k; g = ours[i]; }
            else ours[i] = g;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Tests (party.ini [debug] jumpTrace=1): each hero's time in the air and highest point, with the stage's gravity then.
void JumpTrace(float k) {
    static int on = -1;
    if (on < 0) on = !input::IniPath().empty() && GetPrivateProfileIntW(L"debug", L"jumpTrace", 0, input::IniPath().c_str());
    if (!on) return;
    static ULONGLONG up[6]; static float top[6];
    __try {
        const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        for (int i = 0; st && i < 6; i++) {
            const uintptr_t r = clash::Rec(st, i);
            const float y = *reinterpret_cast<float*>(r + 0x54);
            const bool air = *reinterpret_cast<uint8_t*>(r) && y > 0.5f;
            if (air) { if (!up[i]) { up[i] = GetTickCount64(); top[i] = 0.f; } if (y > top[i]) top[i] = y; }
            else if (up[i]) { Log("jump trace: hero %d in the air %u ms, top %.0f, gravity x %.2f", i, unsigned(GetTickCount64() - up[i]), top[i], k); up[i] = 0; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
// A stage's own gravity (trigger effect "gravity"; TheSplitScreenGuy 2026-12-30: "set the gravity within a stage via a trigger"): every
// frame, x k on the heroes in the air; 1 = as usual. Hero Clash and Boss Clash only, not in Arcade (like platforms).
void PartyStageGravity(float k) {
    JumpTrace(k);
    static bool ons[4] = {};
    bool& on = ons[clash::FallKey()];
    const bool may = clash::g_ffa && selgame::HeroClash() && !ArcadeOn();
    if (!may || std::fabs(k - 1.f) < 0.005f) {
        if (on) { on = false; PartyFallGravity(0.f); }
        return;
    }
    if (!on) Log("clash: the stage's gravity changes");
    on = true;
    PartyFallGravity(k);
}
// A breaking floor's fall, smooth (TheSplitScreenGuy 2026-12-17: "the fighters' sprites jitter when they fall"): in turbo MvC2
// runs an extra fight step on some frames (5 steps per 4 frames at turbo 1; NOTES "Game speed"), so a falling hero
// moved twice as far on every 4th frame - at fall speed a visible stutter. While a hero just drops (lifted from the
// ground by the break, nothing of its own moving it up or down) the mod moves it per drawn frame on a smooth curve:
// its gravity is 0 and its y speed a tiny -kDriveC, so the game's own steps hardly move it (and still count as
// falling), and the distance those steps covered tells how many steps the game ran (turbo) - the curve's pull per
// frame = the game's fall gravity x "fallGravity" x steps-per-frame squared, the same fall as before. A hero the game
// moves itself (a move set its speed or gravity, a hit) goes back to the game at once; near the floor too, with the
// curve's speed, so MvC2 does the landing. Data only (record y / speed / gravity): no game code is changed.
namespace falldrive {
constexpr float kDriveC = 0.5f, kOwnGrav = 0.8036f;
struct D { bool on = false, boss = false; float y = 0.f, v = 0.f, ownG = 0.f; };
struct Run { bool late[6] = {}; D d[6]; float steps = 1.f; bool stepsKnown = false; } g_runs[4];   // per Simultaneous match; steps: game steps per drawn frame (average)
void Release(uintptr_t r, D& d, float steps) {
    if (!d.on) return;
    d.on = false;
    const float s = steps > 0.5f ? steps : 1.f;
    *reinterpret_cast<float*>(r + 0x7C) = -d.v / s;                        // (its speed per game step)
    *reinterpret_cast<uint32_t*>(r + 0x88) = 0xBF4DB6DBu;                  // the game's fall gravity (PartyFallGravity scales it)
}
}  // namespace falldrive
// phase 1: the break (after PartyFloorLift) - drive every hero it put into the fall; 2: every frame of the fall;
// 0: the fall is over - hand everyone back.
// 3: after the fall, every frame: who hasn't landed since the break is still kept from coming down into a gap (Loftstone Reach's first
// match, 2026-12-27: the fall ends with the first heroes on the ground; two who had jumped drifted back over the gap and were out).
void PartyFallDrive(int phase, float k) {
    using namespace falldrive;
    Run& run = g_runs[clash::FallKey()];
    __try {
        const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (!st) return;
        for (int i = 0; i < 6; i++) {
            const uintptr_t r = clash::Rec(st, i);
            D& d = run.d[i];
            float& y = *reinterpret_cast<float*>(r + 0x54);
            float& vy = *reinterpret_cast<float*>(r + 0x7C);
            float& g = *reinterpret_cast<float*>(r + 0x88);
            const bool alive = *reinterpret_cast<uint8_t*>(r) && *reinterpret_cast<uint16_t*>(r + game::kCharHealth) != 0;
            float& x = *reinterpret_cast<float*>(r + 0x50);
            if (phase == 1) run.late[i] = alive;
            if (phase == 3) {
                const float on = clash::Support(x, y);
                if (!alive || !clash::g_noFloor || (on > clash::kPit && y - on < 1.5f)) run.late[i] = false;   // (landed)
                if (!run.late[i] || *reinterpret_cast<uint8_t*>(st + 0x324E6) || *reinterpret_cast<uint8_t*>(r + 0x310)) continue;
            }
            if ((phase == 2 || phase == 3) && alive && clash::g_noFloor) {   // nobody comes down into a gap: over to the nearest solid ground, on the way
                auto firm = [&](float at) { return clash::Support(at, y) > clash::kPit && clash::Support(at - 70.f, y) > clash::kPit && clash::Support(at + 70.f, y) > clash::kPit; };
                if (!firm(x)) for (float q = 10.f; q < 2500.f; q += 10.f) {
                    const float to = firm(x - q) ? x - q : firm(x + q) ? x + q : x;
                    if (to != x) { x += (std::max)(-22.f, (std::min)(22.f, to - x)); break; }
                }
            }
            if (phase == 3) continue;
            const float base = PartyFallGround(x, y);
            if (phase == 0) {
                if (d.on && d.boss) { if (alive) { y = base; vy = 0.f; g = d.ownG; } d.on = false; d.boss = false; continue; }   // (an Abyss form: put on the floor)
                if (d.on && alive) Release(r, d, run.steps);
                d.on = false;
                continue;
            }
            if (phase == 1) {
                d.on = false; d.boss = false;
                if (i == 0) { run.steps = 1.f; run.stepsKnown = false; }
                if (alive && y >= 1.f && vsel::IsBoss(*reinterpret_cast<uint8_t*>(r + 1))) {   // an Abyss form (PartyFloorLift): always moved by us
                    d.on = true; d.boss = true; d.y = y; d.v = 0.f; d.ownG = g;
                    g = 0.f; vy = 0.f;
                    continue;
                }
                // (only heroes the lift put into the game's plain fall: action 03, no speed of their own)
                if (!alive || y < 1.f || *reinterpret_cast<uint8_t*>(r + 0x280) != 3 || vy != 0.f) continue;
                d.on = true; d.y = y; d.v = 0.f;
                g = 0.f; vy = -kDriveC;
                continue;
            }
            if (!d.on) continue;
            if (d.boss) {   // an Abyss form: the same curve every frame, down to the floor (no game fall to hand it to)
                if (!alive) { d.on = false; d.boss = false; continue; }
                d.v += kOwnGrav * k * run.steps * run.steps;
                const float ny = d.y - d.v;
                if (ny <= base) { y = base; vy = 0.f; g = d.ownG; d.on = false; d.boss = false; continue; }
                d.y = ny; y = ny; vy = 0.f; g = 0.f;
                continue;
            }
            if (!alive || g != 0.f || vy != -kDriveC) { if (alive) Release(r, d, run.steps); d.on = false; continue; }
            const float moved = d.y - y;   // what the game's own steps did since our last write
            const float steps = moved / kDriveC;
            if (steps > -0.25f && steps < 4.5f) {
                const float sr = floorf(steps + 0.5f);
                if (!run.stepsKnown) { if (sr >= 1.f) { run.steps = sr; run.stepsKnown = true; } }
                else run.steps += (sr - run.steps) * 0.1f;
            }
            const float s = run.steps;
            d.v += kOwnGrav * k * s * s;
            const float ny = d.y - d.v;
            if (ny - base <= d.v * 2.f + 2.f) { y = ny > base + 1.f ? ny : base + 1.f; d.y = y; Release(r, d, run.steps); continue; }   // near the floor: MvC2 lands it
            d.y = ny; y = ny; vy = -kDriveC; g = 0.f;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// The camera rides the fall: set now (not only at the next CamLock), so the stage's offsets and the camera move in the
// same frame (floortest.ps1: one frame with the stage moved and the camera not yet).
void PartySetFallCam(float c) {
    clash::Fall().cam = c;
    if (clash::Fall().reg && !clash::g_dynCam) {   // regular match: held height + c; the landing (0) gives the camera back
        clash::RegFallCam();
        if (c <= 0.f) clash::Fall().reg = false;
        return;
    }
    if (!clash::g_dynCam || clash::g_camY == 9999.f) return;
    __try {
        const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (!st) return;
        auto F = [st](uintptr_t off) -> float& { return *reinterpret_cast<float*>(st + off); };
        const float cy = clash::g_camY + c, hh = (F(0x6998) - F(0x699C)) * 0.5f;
        F(0x6918) = F(0x6A1C) = F(0x69B8) = cy;
        F(0x6960) = F(0x6A28) = F(0x69C4) = cy;
        F(0x6998) = cy + hh;
        F(0x699C) = cy - hh;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// selui's results table (Hero Clash): ClashResultImpl, given outside the file's anonymous namespace
int ClashKos(int r) { return r >= 0 && r < 6 ? clash::g_stat[r].kos : 0; }
bool ClashResult(int r, int* place, int* dmg, int* hp, int* lives) { return ClashResultImpl(r, place, dmg, hp, lives); }
