// Controller layer for party mode: reads up to 6 game controllers through our own DirectInput
// instance (background, non-exclusive, so the game's own input is unaffected) and converts each
// player's buttons into MvC2 input bits using a per-player mapping.
#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace input {

constexpr int kMaxPlayers = 6;

// Buttons follow the collection's own Controller Settings: each player uses one of its 4 layout rows
// (P1..P4 tabs, machine + 0x2DC + row * 0x80). Pads are read as Xbox pads (XInput when matched, else
// DirectInput with Xbox numbering A0 B1 X2 Y3 LB4 RB5 Back6 Start7 L3 8 R3 9, triggers on Z).
struct Mapping {
    int layoutRow = 0;       // collection layout tab 0..3 (P1..P4)
    int deadzone = 12000;    // left-stick deadzone on a -32768..32767 axis
    bool useHat = true;      // d-pad (POV hat)
    bool useStick = true;    // left stick
};

struct PlayerConfig {
    std::wstring device;     // "" = next free controller; "#n" = n-th controller; else name substring
    Mapping map;
};

struct Config {
    PlayerConfig players[kMaxPlayers];
};

// Loads <dir>\party.ini (writes a commented default if missing). Returns the mode string too.
Config LoadConfig(const std::wstring& dir, std::wstring* mode, std::wstring* log);

// Starts the polling thread (~1 kHz). Safe to call once.
bool Start(HINSTANCE inst, const Config& cfg, void (*log)(const char*));
void Stop();

// Latest state for player 0..5 in MvC2 bit format (directions + LP/HP/LK/HK/A1/A2). 0 if no device.
uint32_t Word(int player);
// One-button actions held (the collection's layout actions 20 / 21): kOneSpecial | kOneHyper. Not part of Word (onebtn.h).
constexpr uint32_t kOneSpecial = 0x01000000, kOneHyper = 0x02000000;
uint32_t OneButton(int player);
bool     Connected(int player);
bool     StartPressed(int player);
// Right thumbstick, vertical: -1 = pushed up, 1 = pushed down, 0 = centred (for scrolling menus).
int      RightStickY(int player);
// Right thumbstick, horizontal: -1 = pushed left, 1 = pushed right, 0 = centred (Hero Clash facing).
int      RightStickX(int player);

// Raw collection pad word of player p (X 0x8000, A 0x4000, Y 0x1000, B 0x2000, LB 0x0100, RB 0x0200, ...;
// test pads / keyboard: their MvC2 word, which uses the same bits for X / A / Y / B and LB = 0x0100).
uint32_t Pad(int player);
// The MvC2 bits (no directions) that pad buttons padMask produce in Word(player) through its layout.
uint32_t PadBits(int player, uint32_t padMask);
// Own button layout of a controller (pad key), party.ini [buttons]: 12 actions, slots X A Y B RB RT LB LT
// Back Start R3 L3, actions as the collection's rows (1 LP, 2 HP, 3 A1, 4 LK, 5 HK, 6 A2, 7.. combinations).
// A pad with one uses it on any seat instead of its player's Controller Settings tab.
bool OwnLayout(const char* key, uint32_t row[12]);      // false = none
void LayoutFor(const char* key, uint32_t row[12]);      // the row the pad uses now (own, else its tab's)
int  LayoutTab(const char* key);                        // the Controller Settings tab 0..3 its seat follows
// The buttons of a player (seat 0..5) set on the editor's Controls page, party.ini [buttons] P1..P6: used by whatever controller
// sits there, before the controller's own ones. The last save counts: SetOwnLayout forgets the row of the seat the pad is
// on, and going back to the game's settings (nullptr) here also forgets the own row of the pad on that seat.
bool PlayerLayout(int seat, uint32_t row[12]);
bool SetPlayerLayout(int seat, const uint32_t* row);
std::string ControlsJson();   // GET /api/controls
void SetOwnLayout(const char* key, const uint32_t* row);   // nullptr = back to the tab; saved to party.ini
// All-CPU Hero Clash (controllers screen, nobody on a seat): the pad `key` sits on player 1 for the select
// (nullptr = none). SetDirectorLive(false) during the fight makes player 1 read as absent (a CPU hero).
void SetDirector(const char* key);
void SetDirectorLive(bool live);
void SetSession(bool on);   // a Party Edition session runs: the seat keys (F5 / F6) work only then
bool DirectorOn();
constexpr uint32_t kPadA = 0x4000, kPadB = 0x2000, kPadY = 0x1000, kPadX = 0x8000, kPadLB = 0x0100, kPadRB = 0x0200;

// Simultaneous select: while a remap is set (game thread), Word / Connected / StartPressed / RightStickY
// of player p read real player map[p] (-1 = absent), so a select running for one pair of players sees
// them as players 1 / 2. nullptr = off. RealPlayer(p) = the real player behind p (-1 = absent).
void SetRemap(const int* map);
int  RealPlayer(int player);

// ---- Controller assignment (the Controllers screen, assign.cpp) -----------------------------------
// Every attached pad (seated or not), the simulated test players, and the keyboard (only while
// "P1 = Keyboard" is on). key = stable identity (DirectInput instance GUID, "TEST<n>", "KEYBOARD").
enum PadKind { kPadDevice = 0, kPadTest = 1, kPadKeyboard = 2 };
struct PadInfo {
    char key[48];
    char name[48];
    uint32_t pad;    // collection pad word (raw buttons: A 0x4000, B 0x2000, Y 0x1000, Start 0x08, Back 0x01, d-pad 0x10..0x80)
    int player;      // current seat 0..5, -1 = not playing
    int kind;        // PadKind
};
int  Pads(PadInfo* out, int max);           // snapshot (any thread)
// Seats from the screen: keys[i] -> players[i] (-1 = not playing). Pads not listed sit out; test pads
// not listed keep their own number when it is free. kbP1: the keyboard is player 1. Saved to party.ini.
void ApplyAssignment(const char (*keys)[48], const int* players, int n, bool kbP1, bool save = true);
bool AssignmentSaved();                     // an assignment exists (from this session or party.ini)
std::vector<std::pair<std::string, int>> SavedSeats();   // all remembered controllers (attached or not) and their seats
bool SavedSeat(const char* key, int* player);   // seat stored for key (-1 = joined, not playing)
bool KeyboardP1();
bool DevKeys();   // party.ini [debug] devKeys=1: the testing keys (F3 - F10) work; off for players (read again every second)
const std::wstring& IniPath();   // party.ini (empty before LoadConfig)

// Probe support: raw state of every attached controller (for the padprobe tool).
bool ProbeInit(HINSTANCE inst, void (*log)(const char*));
int  DeviceCount();
std::string DeviceName(int index);
bool RawState(int index, uint32_t* buttonsLow32, int* hatCentideg, long* x, long* y);
void PollAllForProbe();

}  // namespace input
