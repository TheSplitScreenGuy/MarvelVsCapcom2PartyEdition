#define DIRECTINPUT_VERSION 0x0800
#include "input.h"
#include <dinput.h>
#include <dbt.h>
#include <mmsystem.h>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cwctype>
#include <vector>
#include "game.h"
#include <setupapi.h>
#include <cfgmgr32.h>
#include <hidsdi.h>
#include <initguid.h>   // (defines the DEVPKEY_* below in this file)
#include <devpkey.h>

#pragma comment(lib, "hid.lib")
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "cfgmgr32.lib")
#pragma comment(lib, "dinput8.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "winmm.lib")

namespace input {
namespace {

struct Device {
    IDirectInputDevice8W* dev = nullptr;
    GUID instance{};
    std::wstring name;   // DirectInput product name (party.ini "device" matches this)
    std::wstring shown;  // real product name for the Controllers screen (RealName)
    DIJOYSTATE2 state{};
    bool ok = false;
    int player = -1;  // which player owns it, -1 = unassigned
    int xi = -1;      // matching XInput slot (for the triggers), -1 = not matched yet
    uint32_t pad = 0; // collection pad word (raw buttons), also for pads without a seat
};

// ---- XInput (triggers only; DirectInput reports both triggers on one shared axis) -------------------
struct XPad { WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
struct XState { DWORD packet; XPad pad; };
}  // namespace
}  // namespace input
extern "C" DWORD WINAPI P_XInputGetState(DWORD i, void* s);   // xinput_forward.cpp -> real xinput1_3
namespace input {
namespace {
constexpr int kXSlots = 4;
XState g_x[kXSlots];
bool   g_xOk[kXSlots];

// XInput buttons as an Xbox pad's DirectInput buttons 0..7 (A B X Y LB RB Back Start).
uint32_t XToDiMask(WORD b) {
    uint32_t m = 0;
    if (b & 0x1000) m |= 1;     if (b & 0x2000) m |= 2;     // A, B
    if (b & 0x4000) m |= 4;     if (b & 0x8000) m |= 8;     // X, Y
    if (b & 0x0100) m |= 16;    if (b & 0x0200) m |= 32;    // LB, RB
    if (b & 0x0020) m |= 64;    if (b & 0x0010) m |= 128;   // Back, Start
    return m;
}

IDirectInput8W*        g_di = nullptr;
std::vector<Device>    g_devices;           // poll thread only (and probe tool)
Config                 g_cfg;
HINSTANCE              g_inst = nullptr;
void (*g_log)(const char*) = nullptr;
HANDLE                 g_thread = nullptr;
HANDLE                 g_watch = nullptr;    // DevWatchThread (controllers plugged in / out)
std::atomic<bool>      g_stop{false};
std::atomic<uint32_t>  g_words[kMaxPlayers];
std::atomic<bool>      g_connected[kMaxPlayers];
std::atomic<bool>      g_start[kMaxPlayers];
std::atomic<int>       g_rstickY[kMaxPlayers];   // right stick vertical: -1 up, 1 down, 0 centred
std::atomic<int>       g_rstickX[kMaxPlayers];   // right stick horizontal: -1 left, 1 right, 0 centred
std::atomic<uint32_t>  g_raw[kMaxPlayers];       // collection pad word of the seated device (presets panel: LB / Y / B / A)

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[512];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}

std::string Narrow(const std::wstring& w) {
    std::string s;
    for (wchar_t c : w) s += (c < 128) ? (char)c : '?';
    return s;
}

BOOL CALLBACK EnumCb(LPCDIDEVICEINSTANCEW inst, LPVOID ctx) {
    auto* list = static_cast<std::vector<DIDEVICEINSTANCEW>*>(ctx);
    list->push_back(*inst);
    return DIENUM_CONTINUE;
}

void ReleaseAll() {
    for (auto& d : g_devices) {
        if (d.dev) { d.dev->Unacquire(); d.dev->Release(); }
    }
    g_devices.clear();
}

std::string g_lastDescription;

// Seat overrides set with F5/F6: controller instance GUID -> player. Survive re-enumeration.
struct SeatOverride { GUID instance; int player; };
std::vector<SeatOverride> g_seats;
bool g_f5Down = false, g_f6Down = false;

// Controllers screen assignment: key -> player (-1 = joined but not playing). Guarded by g_assignLock;
// the poll thread applies it (g_assignDirty) so g_devices stays poll-thread only.
struct AssignEntry { std::string key; int player; };
SRWLOCK g_assignLock = SRWLOCK_INIT;
std::vector<AssignEntry> g_assign;
bool g_assignOn = false;
// Director (all-CPU Hero Clash, TheSplitScreenGuy 2026-11-24): a pad on Not Playing that runs the select as player 1 while
// every fighter is a bot. Seated on player 1 by AssignPlayers (not saved to party.ini); player 1 reads as
// absent while g_directorLive is false (the fight), so the game's CPU plays that hero.
std::string g_directorKey;            // guarded by g_assignLock
std::atomic<bool> g_directorOn{false}, g_directorLive{true};
bool DirectorMuted(int realP) { return realP == 0 && g_directorOn.load() && !g_directorLive.load(); }
std::atomic<bool> g_assignDirty{false};
std::atomic<bool> g_kbP1{false};
std::atomic<uint32_t> g_kbWord{0};
std::atomic<int> g_testSeat[kMaxPlayers];
std::atomic<uint32_t> g_testMask{0};   // simulated players running (ptest; set by the test channel)
std::wstring g_ini;

std::string GuidKey(const GUID& g) {
    char b[48];
    _snprintf_s(b, sizeof(b), _TRUNCATE, "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X", g.Data1, g.Data2,
                g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return b;
}

// Key of device i: its instance GUID, plus "#n" when an earlier device reports the same GUID (Steam
// Input's virtual pads may share one).
std::string DevKey(size_t i);

bool LookupSeat(const std::string& key, int* player) {   // caller holds g_assignLock (shared)
    for (const auto& e : g_assign) if (e.key == key) { *player = e.player; return true; }
    return false;
}

// Snapshot published by the poll thread for the screen.
SRWLOCK g_padsLock = SRWLOCK_INIT;
std::vector<PadInfo> g_pads;

int AttachedCount() {
    std::vector<DIDEVICEINSTANCEW> found;
    g_di->EnumDevices(DI8DEVCLASS_GAMECTRL, EnumCb, &found, DIEDFL_ATTACHEDONLY);
    return (int)found.size();
}

void AssignPlayers();

// ---- Real pad names for the Controllers screen (TheSplitScreenGuy 2026-12-18) -----------------------------------------------
// DirectInput gives every Xbox-protocol pad the same name ("Controller (Xbox 360 Controller for Windows)"), so the
// screen asks, in order: the HID product string, then the USB / Bluetooth device's own description (walking up
// from the HID node), then a VID/PID table, then the old name. Generic answers ("Wireless Controller" is what a
// DualSense reports, "Controller (...)" is the XInput wrapper) are skipped. Steam Input's virtual pads (Steam Deck,
// or Steam Input on for the game) hide the real pad: they show as "Steam pad 1", "Steam pad 2"...
bool GenericName(std::wstring n) {
    while (!n.empty() && iswspace(n.back())) n.pop_back();
    for (auto& c : n) c = (wchar_t)towlower(c);
    if (n.size() < 3) return true;
    if (n.compare(0, 11, L"controller ") == 0) return true;   // "Controller (XBOX 360 For Windows)" and the like
    static const wchar_t* kGeneric[] = {
        L"controller", L"wireless controller", L"gamepad", L"game controller", L"usb gamepad", L"usb joystick",
        L"joystick", L"hid-compliant game controller", L"usb input device", L"hid-compliant device",
        L"bluetooth hid device", L"usb composite device", L"xinput compatible hid device", L"usb device",
        L"generic usb joystick", L"twin usb joystick", L"usb gamepad ", L"bluetooth low energy gatt compliant hid device"};
    for (const wchar_t* g : kGeneric) if (n == g) return true;
    return false;
}

struct KnownPad { uint16_t vid, pid; const wchar_t* name; };   // pid 0 = any product of that maker
const KnownPad kKnownPads[] = {
    {0x045E, 0x028E, L"Xbox 360 Controller"}, {0x045E, 0x028F, L"Xbox 360 Wireless Controller"},
    {0x045E, 0x0719, L"Xbox 360 Wireless Controller"}, {0x045E, 0x02D1, L"Xbox One Controller"},
    {0x045E, 0x02DD, L"Xbox One Controller"}, {0x045E, 0x02E0, L"Xbox One S Controller"},
    {0x045E, 0x02EA, L"Xbox One S Controller"}, {0x045E, 0x02FD, L"Xbox One S Controller"},
    {0x045E, 0x02E3, L"Xbox Elite Controller"}, {0x045E, 0x0B00, L"Xbox Elite Series 2"},
    {0x045E, 0x0B05, L"Xbox Elite Series 2"}, {0x045E, 0x0B22, L"Xbox Elite Series 2"},
    {0x045E, 0x0B12, L"Xbox Series X|S Controller"}, {0x045E, 0x0B13, L"Xbox Series X|S Controller"},
    {0x045E, 0x0B20, L"Xbox Series X|S Controller"}, {0x045E, 0x0B21, L"Xbox Adaptive Controller"},
    {0x045E, 0, L"Xbox Controller"},
    {0x054C, 0x0268, L"DualShock 3"}, {0x054C, 0x05C4, L"DualShock 4"}, {0x054C, 0x09CC, L"DualShock 4"},
    {0x054C, 0x0BA0, L"DualShock 4 (adaptor)"}, {0x054C, 0x0CE6, L"DualSense"}, {0x054C, 0x0DF2, L"DualSense Edge"},
    {0x054C, 0, L"PlayStation Controller"},
    {0x057E, 0x2009, L"Switch Pro Controller"}, {0x057E, 0x2006, L"Joy-Con (L)"}, {0x057E, 0x2007, L"Joy-Con (R)"},
    {0x057E, 0x2017, L"SNES Controller (Switch)"}, {0x057E, 0x2019, L"N64 Controller (Switch)"},
    {0x057E, 0x201E, L"Genesis Controller (Switch)"}, {0x057E, 0, L"Nintendo Controller"},
    {0x0F0D, 0x00C1, L"HORIPAD for Switch"}, {0x0F0D, 0, L"HORI Controller"},
    {0x046D, 0xC21D, L"Logitech F310"}, {0x046D, 0xC21E, L"Logitech F510"}, {0x046D, 0xC21F, L"Logitech F710"},
    {0x046D, 0, L"Logitech Controller"},
    {0x2DC8, 0, L"8BitDo Controller"}, {0x0E6F, 0, L"PDP Controller"}, {0x24C6, 0, L"PowerA Controller"},
    {0x20D6, 0, L"PowerA Controller"}, {0x0738, 0, L"Mad Catz Controller"}, {0x1532, 0, L"Razer Controller"},
    {0x3537, 0, L"GameSir Controller"}, {0x2E24, 0, L"Hyperkin Controller"}, {0x0079, 0x0011, L"USB SNES-style Pad"},
    {0x146B, 0, L"Nacon Controller"}, {0x0C12, 0, L"Zeroplus Adaptor"}, {0x1209, 0x2882, L"Brook Adaptor"},
    {0x28DE, 0x1205, L"Steam Deck"}, {0x28DE, 0x1102, L"Steam Controller"}, {0x28DE, 0x1142, L"Steam Controller"},
};
constexpr uint16_t kSteamVid = 0x28DE, kSteamVirtualPid = 0x11FF;

// HID product string, then the device nodes' own descriptions (HID node and up to 3 parents).
std::wstring HidAndNodeName(IDirectInputDevice8W* dev) {
    DIPROPGUIDANDPATH gp{};
    gp.diph.dwSize = sizeof(gp);
    gp.diph.dwHeaderSize = sizeof(DIPROPHEADER);
    gp.diph.dwHow = DIPH_DEVICE;
    if (FAILED(dev->GetProperty(DIPROP_GUIDANDPATH, &gp.diph)) || !gp.wszPath[0]) return L"";
    HANDLE h = CreateFileW(gp.wszPath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        wchar_t buf[128] = {};
        BOOL ok = HidD_GetProductString(h, buf, sizeof(buf) - sizeof(wchar_t));
        CloseHandle(h);
        if (ok && !GenericName(buf)) return buf;
    }
    wchar_t id[512] = {};
    ULONG size = sizeof(id);
    DEVPROPTYPE type = 0;
    if (CM_Get_Device_Interface_PropertyW(gp.wszPath, &DEVPKEY_Device_InstanceId, &type, reinterpret_cast<PBYTE>(id),
                                          &size, 0) != CR_SUCCESS) return L"";
    DEVINST node = 0;
    if (CM_Locate_DevNodeW(&node, id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return L"";
    for (int up = 0; up < 4 && node; up++) {
        const DEVPROPKEY* keys[] = {&DEVPKEY_Device_BusReportedDeviceDesc, &DEVPKEY_Device_FriendlyName};
        for (const DEVPROPKEY* k : keys) {
            wchar_t v[256] = {};
            ULONG vs = sizeof(v);
            if (CM_Get_DevNode_PropertyW(node, k, &type, reinterpret_cast<PBYTE>(v), &vs, 0) == CR_SUCCESS &&
                type == DEVPROP_TYPE_STRING && !GenericName(v))
                return v;
        }
        DEVINST parent = 0;
        if (CM_Get_Parent(&parent, node, 0) != CR_SUCCESS) break;
        node = parent;
    }
    return L"";
}

std::wstring RealName(IDirectInputDevice8W* dev, const DIDEVICEINSTANCEW& fi, int* steamIndex) {
    // guidProduct = {PID VID, 0, 0, "\0\0PIDVID"} for HID devices
    const uint8_t* d4 = fi.guidProduct.Data4;
    bool hasIds = memcmp(d4 + 2, "PIDVID", 6) == 0;
    uint16_t vid = uint16_t(fi.guidProduct.Data1 & 0xFFFF), pid = uint16_t(fi.guidProduct.Data1 >> 16);
    if (hasIds && vid == kSteamVid && pid == kSteamVirtualPid) {
        wchar_t b[32];
        _snwprintf_s(b, _TRUNCATE, L"Steam pad %d", ++*steamIndex);
        return b;
    }
    std::wstring n = dev ? HidAndNodeName(dev) : L"";
    if (!n.empty()) return n;
    if (hasIds) {
        for (const KnownPad& k : kKnownPads) if (k.vid == vid && k.pid == pid) return k.name;
        for (const KnownPad& k : kKnownPads) if (k.vid == vid && k.pid == 0) return k.name;
    }
    std::wstring old = fi.tszProductName;
    if (old.compare(0, 12, L"Controller (") == 0 && old.back() == L')') old = old.substr(12, old.size() - 13);   // "(Xbox 360 Controller for Windows)"
    return old.empty() ? std::wstring(L"Controller") : old;
}

// (Re)enumerates attached game controllers and assigns them to players per config.
void Enumerate() {
    ReleaseAll();
    std::vector<DIDEVICEINSTANCEW> found;
    g_di->EnumDevices(DI8DEVCLASS_GAMECTRL, EnumCb, &found, DIEDFL_ATTACHEDONLY);
    int steamIdx = 0;
    for (auto& fi : found) {
        Device d;
        d.instance = fi.guidInstance;
        d.name = fi.tszProductName;
        Logf("  found \"%s\" (instance \"%s\") product %s type 0x%08lX", Narrow(fi.tszProductName).c_str(),
             Narrow(fi.tszInstanceName).c_str(), GuidKey(fi.guidProduct).c_str(), fi.dwDevType);
        if (FAILED(g_di->CreateDevice(fi.guidInstance, &d.dev, nullptr))) continue;
        if (FAILED(d.dev->SetDataFormat(&c_dfDIJoystick2)) ||
            FAILED(d.dev->SetCooperativeLevel(nullptr, DISCL_BACKGROUND | DISCL_NONEXCLUSIVE))) {
            // Some devices refuse a null window; fall back to the desktop window.
            if (FAILED(d.dev->SetCooperativeLevel(GetDesktopWindow(), DISCL_BACKGROUND | DISCL_NONEXCLUSIVE))) {
                d.dev->Release();
                continue;
            }
        }
        // Normalise all axes to -32768..32767.
        DIPROPRANGE range{};
        range.diph.dwSize = sizeof(range);
        range.diph.dwHeaderSize = sizeof(DIPROPHEADER);
        range.diph.dwHow = DIPH_DEVICE;
        range.lMin = -32768;
        range.lMax = 32767;
        d.dev->SetProperty(DIPROP_RANGE, &range.diph);
        d.shown = RealName(d.dev, fi, &steamIdx);
        if (d.shown != d.name) Logf("  shown as \"%s\"", Narrow(d.shown).c_str());
        d.dev->Acquire();
        g_devices.push_back(d);
    }
    AssignPlayers();
}

// Seats the attached devices (poll thread): config order, then the Controllers screen, then F5/F6.
void AssignPlayers() {
    for (auto& d : g_devices) d.player = -1;
    // Assign devices to players: explicit "#n" / name matches first, then free ones in order.
    std::vector<bool> taken(g_devices.size(), false);
    int owner[kMaxPlayers];
    for (int p = 0; p < kMaxPlayers; p++) owner[p] = -1;
    for (int p = 0; p < kMaxPlayers; p++) {
        const std::wstring& want = g_cfg.players[p].device;
        if (want.empty()) continue;
        if (want[0] == L'#') {
            int n = _wtoi(want.c_str() + 1);
            if (n >= 0 && n < (int)g_devices.size() && !taken[n]) { owner[p] = n; taken[n] = true; }
            continue;
        }
        std::wstring lw = want;
        for (auto& c : lw) c = (wchar_t)towlower(c);
        for (size_t i = 0; i < g_devices.size(); i++) {
            if (taken[i]) continue;
            std::wstring ln = g_devices[i].name;
            for (auto& c : ln) c = (wchar_t)towlower(c);
            if (ln.find(lw) != std::wstring::npos) { owner[p] = (int)i; taken[i] = true; break; }
        }
    }
    size_t next = 0;
    for (int p = 0; p < kMaxPlayers; p++) {
        if (owner[p] >= 0 || !g_cfg.players[p].device.empty()) continue;
        while (next < g_devices.size() && taken[next]) next++;
        if (next < g_devices.size()) { owner[p] = (int)next; taken[next] = true; }
    }
    for (int p = 0; p < kMaxPlayers; p++) {
        if (owner[p] >= 0) g_devices[owner[p]].player = p;
    }
    // Controllers screen: its seats replace the default order (pads it doesn't know sit out).
    AcquireSRWLockShared(&g_assignLock);
    bool assignOn = g_assignOn;
    if (assignOn) {
        for (size_t i = 0; i < g_devices.size(); i++) {
            int pl = -1;
            LookupSeat(DevKey(i), &pl);
            g_devices[i].player = pl >= 0 && pl < kMaxPlayers ? pl : -1;
        }
        bool taken2[kMaxPlayers] = {};
        if (g_kbP1) taken2[0] = true;
        for (auto& d : g_devices) if (d.player >= 0) taken2[d.player] = true;
        for (int k = 0; k < kMaxPlayers; k++) {
            int pl = -1;
            char key[16];
            _snprintf_s(key, sizeof(key), _TRUNCATE, "TEST%d", k + 1);
            if (!LookupSeat(key, &pl)) pl = taken2[k] ? -1 : k;   // unknown test pad: own number if free
            if (pl >= 0) taken2[pl] = true;
            g_testSeat[k] = pl;
        }
        // All-CPU Hero Clash: the director pad sits on player 1 (picks at the select; gated in the fight).
        // (Only a real controller or keyboard-P1 counts as using seat 1 here: an unlisted test pad that isn't
        // running also gets "its own number" above, which blocked a real pad as director - TheSplitScreenGuy 2026-11-24.)
        bool seat1 = g_kbP1;
        for (auto& d : g_devices) if (d.player == 0) seat1 = true;
        uint32_t mask = g_testMask.load();
        for (int k = 0; k < kMaxPlayers; k++) if (((mask >> k) & 1) && g_testSeat[k] == 0 && g_directorKey.compare(0, 4, "TEST") != 0) seat1 = true;
        if (!g_directorKey.empty() && !seat1) {
            for (size_t i = 0; i < g_devices.size(); i++) if (DevKey(i) == g_directorKey) g_devices[i].player = 0;
            for (int k = 0; k < kMaxPlayers; k++) {
                char key[16];
                _snprintf_s(key, sizeof(key), _TRUNCATE, "TEST%d", k + 1);
                if (g_directorKey == key) g_testSeat[k] = 0;
            }
        }
    }
    ReleaseSRWLockShared(&g_assignLock);
    if (!assignOn && g_kbP1) {      // keyboard is player 1 without a saved screen: pads start at player 2
        for (auto& d : g_devices) if (d.player >= 0 && d.player < kMaxPlayers - 1) d.player++; else d.player = -1;
    }
    // Apply F5/F6 seat overrides: move that controller to its chosen player (swapping if taken).
    for (const auto& s : g_seats) {
        for (auto& d : g_devices) {
            if (d.instance != s.instance || d.player == s.player) continue;
            for (auto& other : g_devices) if (other.player == s.player) other.player = d.player;
            d.player = s.player;
        }
    }
    for (int p = 0; p < kMaxPlayers; p++) { g_connected[p] = false; g_words[p] = 0; g_start[p] = false; }
    for (auto& d : g_devices) if (d.player >= 0) g_connected[d.player] = true;
    // Only log when the assignment actually changed.
    std::string desc = "controllers: " + std::to_string(g_devices.size()) + " attached" +
                       (g_kbP1 ? ", keyboard = player 1" : "");
    for (size_t i = 0; i < g_devices.size(); i++)
        desc += "\n  #" + std::to_string(i) + " " + Narrow(g_devices[i].name) + " -> " +
                (g_devices[i].player >= 0 ? "player " + std::to_string(g_devices[i].player + 1) : std::string("unused")) +
                " {" + DevKey(i) + "}";
    for (int k = 0; k < kMaxPlayers; k++)
        if (g_testSeat[k] != k) desc += "\n  test pad " + std::to_string(k + 1) + " -> " +
                                        (g_testSeat[k] >= 0 ? "player " + std::to_string(g_testSeat[k] + 1) : std::string("unused"));
    for (int p = 0; p < kMaxPlayers; p++)
        if (!g_cfg.players[p].device.empty() && owner[p] < 0)
            desc += "\n  player " + std::to_string(p + 1) + ": no controller matches \"" + Narrow(g_cfg.players[p].device) + "\"";
    if (desc != g_lastDescription) {
        g_lastDescription = desc;
        size_t start = 0;
        while (start <= desc.size()) {
            size_t nl = desc.find('\n', start);
            Logf("%s", desc.substr(start, nl == std::string::npos ? std::string::npos : nl - start).c_str());
            if (nl == std::string::npos) break;
            start = nl + 1;
        }
    }
}

// Logs button presses per player (rising edges only), rate-limited, so you can see which pad is which.
void LogPresses(int p, uint32_t prev, uint32_t now) {
    static DWORD windowStart = 0; static int count = 0;
    uint32_t down = now & ~prev & (0xFE00 | kOneSpecial | kOneHyper);  // buttons only, not directions
    if (!down) return;
    DWORD t = GetTickCount();
    if (t - windowStart > 1000) { windowStart = t; count = 0; }
    if (++count > 10) return;
    std::string names;
    if (down & game::kLP) names += " LP";
    if (down & game::kHP) names += " HP";
    if (down & game::kLK) names += " LK";
    if (down & game::kHK) names += " HK";
    if (down & game::kA1) names += " A1";
    if (down & game::kA2) names += " A2";
    if (down & kOneSpecial) names += " Special";
    if (down & kOneHyper) names += " Hyper";
    Logf("player %d pressed%s", p + 1, names.c_str());
}

bool PollDevice(Device& d) {
    if (!d.dev) return false;
    HRESULT hr = d.dev->Poll();
    if (FAILED(hr)) {
        d.dev->Acquire();
        d.dev->Poll();
    }
    hr = d.dev->GetDeviceState(sizeof(d.state), &d.state);
    if (FAILED(hr)) {
        d.dev->Acquire();
        hr = d.dev->GetDeviceState(sizeof(d.state), &d.state);
    }
    d.ok = SUCCEEDED(hr);
    return d.ok;
}

bool Btn(const DIJOYSTATE2& s, int i) { return i >= 0 && i < 128 && (s.rgbButtons[i] & 0x80); }

// Reads the XInput slots and pairs each with its DirectInput device: the same pad shows the same
// buttons held in both APIs, so a slot is matched once exactly one unmatched device holds exactly
// its buttons (or right away when there is just one of each).
void PollXInput() {
    for (int i = 0; i < kXSlots; i++) {
        WORD before = g_x[i].pad.buttons;
        bool ok = P_XInputGetState(i, &g_x[i]) == ERROR_SUCCESS;
        if (ok != g_xOk[i]) Logf("xinput: pad %d %s", i + 1, ok ? "connected" : "gone");
        if (ok) {   // diagnostics: rising buttons per XInput slot (rate-limited)
            WORD down = g_x[i].pad.buttons & ~before;
            static DWORD win = 0; static int cnt = 0;
            DWORD t = GetTickCount();
            if (t - win > 1000) { win = t; cnt = 0; }
            if (down && ++cnt <= 8) Logf("xinput: pad %d pressed 0x%04X", i + 1, down);
        }
        if (!ok && g_xOk[i])
            for (auto& d : g_devices) if (d.xi == i) d.xi = -1;   // unplugged
        g_xOk[i] = ok;
    }
    auto matched = [](int i) { for (auto& d : g_devices) if (d.xi == i) return true; return false; };
    int freeSlots = 0, freeDevs = 0, lastSlot = -1;
    Device* lastDev = nullptr;
    for (int i = 0; i < kXSlots; i++) if (g_xOk[i] && !matched(i)) { freeSlots++; lastSlot = i; }
    for (auto& d : g_devices) if (d.ok && d.xi < 0) { freeDevs++; lastDev = &d; }
    if (freeSlots == 0 || freeDevs == 0) return;
    if (freeSlots == 1 && freeDevs == 1 && g_devices.size() == 1) {
        lastDev->xi = lastSlot;
        Logf("triggers: controller \"%s\" = XInput pad %d", Narrow(lastDev->name).c_str(), lastSlot + 1);
        return;
    }
    for (int i = 0; i < kXSlots; i++) {
        if (!g_xOk[i] || matched(i)) continue;
        uint32_t want = XToDiMask(g_x[i].pad.buttons);
        if (!want) continue;
        Device* hit = nullptr;
        int hits = 0;
        for (auto& d : g_devices) {
            if (!d.ok || d.xi >= 0) continue;
            uint32_t have = 0;
            for (int b = 0; b < 8; b++) if (d.state.rgbButtons[b] & 0x80) have |= 1u << b;
            if (have == want) { hit = &d; hits++; }
        }
        if (hits == 1) {
            hit->xi = i;
            Logf("triggers: controller \"%s\" = XInput pad %d", Narrow(hit->name).c_str(), i + 1);
        }
    }
}

// ---- Collection pad format and button layouts ------------------------------------------------------
// The collection's pad word (sPad "On", from XInput in FUN_1401e6760): X 0x8000, A 0x4000, Y 0x1000,
// B 0x2000, LB 0x0100, RB 0x0200, LT 0x0400, RT 0x0800, Back 0x01, Start 0x08, L3 0x02, R3 0x04,
// d-pad up 0x10, right 0x20, down 0x40, left 0x80.
constexpr uint32_t kPadStart = 0x08;
// Layout slot k -> pad bit (exe table 0x140A33EF0): X A Y B RB RT LB LT Back Start R3 L3.
constexpr uint32_t kSlotBits[12] = {0x8000, 0x4000, 0x1000, 0x2000, 0x0200, 0x0800,
                                    0x0100, 0x0400, 0x0001, 0x0008, 0x0004, 0x0002};
// Layout action -> MvC2 bits (exe table 0x140A33F50): 1 LP, 2 HP, 3 A1, 4 LK, 5 HK, 6 A2, 7.. combos.
constexpr uint32_t kActionBits[20] = {0,      0x8000, 0x1000, 0x0200, 0x4000, 0x2000, 0x0800,
                                      0x9200, 0x6800, 0xC000, 0x3000, 0x0A00, 0x9000, 0x8200,
                                      0x1200, 0x5000, 0x6000, 0x4800, 0x2800, 0xD000};
// Collection default (also used before a game has loaded its layouts): X LP, A LK, Y HP, B HK, RB A2...
constexpr uint32_t kDefaultRow[12] = {1, 4, 2, 5, 6, 12, 3, 16, 0, 0, 0, 0};   // RT LP+HP, LB A1, LT LK+HK
constexpr uintptr_t kLayoutTable = 0x140AC6D40 + 0x2DC;   // machine + 0x2DC, row stride 0x80

bool ReadRow(int row, uint32_t out[12]) {
    __try {
        memcpy(out, reinterpret_cast<const void*>(kLayoutTable + uintptr_t(row) * 0x80), 12 * 4);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    for (int k = 0; k < 12; k++) if (out[k]) return true;
    return false;   // empty row: no game loaded yet
}

// Pad word -> MvC2 word through the player's layout row. Turbo (high byte) is not supported; the collection's
// one-button Special / Hyper (0x14, 0x15) become kOneSpecial / kOneHyper (e178), its other scripted actions do nothing.
uint32_t ApplyRow(uint32_t pad, const uint32_t r[12]);
void TabRow(int row, uint32_t r[12]) {
    if (row < 0 || row > 3 || !ReadRow(row, r)) memcpy(r, kDefaultRow, 12 * 4);
}
uint32_t ApplyLayout(uint32_t pad, int row) {
    uint32_t r[12];
    TabRow(row, r);
    return ApplyRow(pad, r);
}

// Own button layouts per controller (future-work item 19): party.ini [buttons] <pad key>=12 actions (the
// collection's row format). A pad with one uses it on any seat, instead of its player's Controller Settings tab
// (P5 / P6 had to borrow tabs 3 / 4). Set from the Buttons page (assign.cpp: Controllers screen / pause menu).
struct OwnRow { std::string key; uint32_t row[12]; };
SRWLOCK g_ownLock = SRWLOCK_INIT;
std::vector<OwnRow> g_own;                    // guarded by g_ownLock
bool g_playerOwn[kMaxPlayers] = {};           // seated pad has its own row (poll thread writes, g_ownLock)
uint32_t g_playerRow[kMaxPlayers][12] = {};
bool FindOwn(const std::string& key, uint32_t r[12]) {
    bool found = false;
    AcquireSRWLockShared(&g_ownLock);
    for (const auto& o : g_own) if (o.key == key) { memcpy(r, o.row, 12 * 4); found = true; break; }
    ReleaseSRWLockShared(&g_ownLock);
    return found;
}

std::string SeatKey(int seat) { return "P" + std::to_string(seat + 1); }   // the editor's Controls page (PlayerLayout)

uint32_t ApplyRow(uint32_t pad, const uint32_t r[12]) {
    uint32_t w = pad & 0xF0;   // directions pass through
    w |= pad & kPadStart;      // Start too: MvC2's Start (the taunt in a match) is the same bit, 0x0008
    for (int k = 0; k < 12; k++) {
        if (!(pad & kSlotBits[k])) continue;
        uint32_t a = r[k] & 0xFFFF;
        if (a < 20) w |= kActionBits[a];
        else if (a == 20) w |= kOneSpecial;
        else if (a == 21) w |= kOneHyper;
    }
    return w;
}

uint32_t CancelOpposites(uint32_t w) {
    if ((w & (game::kLeft | game::kRight)) == (game::kLeft | game::kRight)) w &= ~(game::kLeft | game::kRight);
    if ((w & (game::kUp | game::kDown)) == (game::kUp | game::kDown)) w &= ~(game::kUp | game::kDown);
    return w;
}

// XInput pad -> collection pad word (same conversion as the collection's FUN_1401e6760).
uint32_t PadFromX(const XPad& p, const Mapping& m) {
    WORD b = p.buttons;
    uint32_t w = 0;
    if (m.useHat) {
        if (b & 0x0001) w |= game::kUp;
        if (b & 0x0002) w |= game::kDown;
        if (b & 0x0004) w |= game::kLeft;
        if (b & 0x0008) w |= game::kRight;
    }
    if (m.useStick) {
        if (p.lx < -m.deadzone) w |= game::kLeft;
        if (p.lx > m.deadzone) w |= game::kRight;
        if (p.ly > m.deadzone) w |= game::kUp;     // XInput y points up
        if (p.ly < -m.deadzone) w |= game::kDown;
    }
    w = CancelOpposites(w);
    if (b & 0x0010) w |= 0x0008;   // Start
    if (b & 0x0020) w |= 0x0001;   // Back
    if (b & 0x0040) w |= 0x0002;   // L3
    if (b & 0x0080) w |= 0x0004;   // R3
    if (b & 0x0100) w |= 0x0100;   // LB
    if (b & 0x0200) w |= 0x0200;   // RB
    if (b & 0x1000) w |= 0x4000;   // A
    if (b & 0x2000) w |= 0x2000;   // B
    if (b & 0x4000) w |= 0x8000;   // X
    if (b & 0x8000) w |= 0x1000;   // Y
    if (p.lt > 30) w |= 0x0400;    // LT
    if (p.rt > 30) w |= 0x0800;    // RT
    return w;
}

// DirectInput pad (Xbox numbering) -> collection pad word.
uint32_t PadFromDi(const DIJOYSTATE2& s, const Mapping& m) {
    uint32_t w = 0;
    if (m.useHat) {
        DWORD pov = s.rgdwPOV[0];
        if (LOWORD(pov) != 0xFFFF) {
            // centidegrees clockwise from up; 8 sectors of 45 degrees
            int sector = (int)(((pov + 2250) % 36000) / 4500);
            static const uint32_t dirs[8] = {
                game::kUp, game::kUp | game::kRight, game::kRight, game::kDown | game::kRight,
                game::kDown, game::kDown | game::kLeft, game::kLeft, game::kUp | game::kLeft};
            w |= dirs[sector];
        }
    }
    if (m.useStick) {
        if (s.lX < -m.deadzone) w |= game::kLeft;
        if (s.lX > m.deadzone) w |= game::kRight;
        if (s.lY < -m.deadzone) w |= game::kUp;
        if (s.lY > m.deadzone) w |= game::kDown;
    }
    w = CancelOpposites(w);
    static const uint32_t kDiBits[10] = {0x4000, 0x2000, 0x8000, 0x1000, 0x0100, 0x0200, 0x0001, 0x0008, 0x0002, 0x0004};
    for (int i = 0; i < 10; i++) if (Btn(s, i)) w |= kDiBits[i];
    if (s.lZ > 16000) w |= 0x0400;    // LT (DirectInput: both triggers share Z)
    if (s.lZ < -16000) w |= 0x0800;   // RT
    return w;
}

uint32_t PadWord(const Device& d, const Mapping& m) {
    if (d.xi >= 0 && g_xOk[d.xi]) return PadFromX(g_x[d.xi].pad, m);
    return PadFromDi(d.state, m);
}

// ---- Test channel ---------------------------------------------------------------------------------
// A test tool can simulate players through the shared-memory block "Local\MvC2PartyTest".
// Simulated players count as connected only while the tool's heartbeat keeps changing.
struct TestBlock {
    uint32_t magic;          // 'MPT1'
    uint32_t heartbeat;      // incremented by the tool ~100x per second
    uint32_t connectedMask;  // bit p = player p simulated
    uint32_t words[kMaxPlayers];
};
constexpr uint32_t kTestMagic = 0x3154504D;  // "MPT1"
HANDLE         g_testMap = nullptr;
const TestBlock* g_test = nullptr;
uint32_t       g_testLastBeat = 0;
DWORD          g_testLastBeatTick = 0;
DWORD          g_testLastOpenTry = 0;
std::atomic<uint32_t> g_testWords[kMaxPlayers];

void PollTestChannel() {
    DWORD now = GetTickCount();
    if (!g_test) {
        if (now - g_testLastOpenTry < 500) return;
        g_testLastOpenTry = now;
        g_testMap = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Local\\MvC2PartyTest");
        if (!g_testMap) return;
        g_test = static_cast<const TestBlock*>(MapViewOfFile(g_testMap, FILE_MAP_READ, 0, 0, sizeof(TestBlock)));
        if (!g_test) { CloseHandle(g_testMap); g_testMap = nullptr; return; }
        g_testLastBeat = g_test->heartbeat;
        g_testLastBeatTick = now;
        Logf("test channel opened");
    }
    if (g_test->magic != kTestMagic) return;
    uint32_t beat = g_test->heartbeat;
    if (beat != g_testLastBeat) { g_testLastBeat = beat; g_testLastBeatTick = now; }
    if (now - g_testLastBeatTick > 1000) {
        // Tool stopped: drop the simulated players and close the view.
        g_testMask = 0;
        for (int p = 0; p < kMaxPlayers; p++) g_testWords[p] = 0;
        UnmapViewOfFile(g_test); g_test = nullptr;
        CloseHandle(g_testMap); g_testMap = nullptr;
        Logf("test channel closed");
        return;
    }
    uint32_t prevMask = g_testMask.load();
    g_testMask = g_test->connectedMask;
    if (prevMask != g_test->connectedMask) Logf("test players mask = 0x%02X", g_test->connectedMask);
    for (int p = 0; p < kMaxPlayers; p++) {
        uint32_t w = g_test->words[p];
        LogPresses(p, g_testWords[p].load(), w);
        g_testWords[p] = w;
    }
}

// F5 / F6: move the controller seated on side 0 (players 1/3/5) or side 1 (players 2/4/6) to the
// next seat on that side. Handy for testing with fewer than 6 controllers.
void CycleSeat(int side) {
    for (auto& d : g_devices) {
        if (d.player < 0 || d.player % 2 != side) continue;
        int from = d.player;
        int to = from + 2 >= kMaxPlayers ? side : from + 2;
        // If another controller already sits there, swap them.
        for (auto& other : g_devices) if (&other != &d && other.player == to) other.player = from;
        d.player = to;
        g_words[from] = 0;
        g_connected[from] = false;
        for (auto& o : g_devices) if (o.player >= 0) g_connected[o.player] = true;
        bool found = false;
        for (auto& s : g_seats) if (s.instance == d.instance) { s.player = to; found = true; }
        if (!found) g_seats.push_back({d.instance, to});
        Logf("seat change: controller \"%s\" is now player %d (was %d)", Narrow(d.name).c_str(), to + 1, from + 1);
        return;
    }
    Logf("seat change: no controller on the %s side", side == 0 ? "P1 (players 1/3/5)" : "P2 (players 2/4/6)");
}

// (2026-12-24: only in a Party Edition session with the game in front; they used to work in every game and on the desktop)
volatile LONG g_session = 0;
bool GameHasFocus();
void CheckSeatKeys() {
    const bool on = g_session && DevKeys() && GameHasFocus();
    bool f5 = on && (GetAsyncKeyState(VK_F5) & 0x8000) != 0;
    bool f6 = on && (GetAsyncKeyState(VK_F6) & 0x8000) != 0;
    if (f5 && !g_f5Down) CycleSeat(0);
    if (f6 && !g_f6Down) CycleSeat(1);
    g_f5Down = f5;
    g_f6Down = f6;
}

// Keyboard as player 1 ("P1 = Keyboard" on the Controllers screen). Keys follow the collection's MvC2
// keyboard Type A by default (WASD, U LP, I HP, O A1, J LK, K HK, L A2, F1 Start); party.ini [keyboard]
// overrides them (a letter / digit, or a virtual-key code like 0x70). Only while the game has focus.
struct KeyBind { const wchar_t* name; int vk; uint32_t bit; };
KeyBind g_keys[] = {
    {L"up", 'W', game::kUp}, {L"down", 'S', game::kDown}, {L"left", 'A', game::kLeft}, {L"right", 'D', game::kRight},
    {L"lp", 'U', game::kLP}, {L"hp", 'I', game::kHP}, {L"a1", 'O', game::kA1},
    {L"lk", 'J', game::kLK}, {L"hk", 'K', game::kHK}, {L"a2", 'L', game::kA2}, {L"start", VK_F1, 0x0008},
    {L"special", 0, kOneSpecial}, {L"hyper", 0, kOneHyper},   // (no key unless party.ini sets one)
};

bool GameHasFocus() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

uint32_t KeyboardWord() {
    if (!GameHasFocus()) return 0;
    uint32_t w = 0;
    for (const auto& k : g_keys) if (k.vk && (GetAsyncKeyState(k.vk) & 0x8000)) w |= k.bit;
    return CancelOpposites(w);
}

std::string DevKey(size_t i) {
    int dup = 0;
    for (size_t j = 0; j < i && j < g_devices.size(); j++) if (g_devices[j].instance == g_devices[i].instance) dup++;
    std::string k = GuidKey(g_devices[i].instance);
    if (dup) k += "#" + std::to_string(dup);
    return k;
}

void PublishPads() {
    std::vector<PadInfo> v;
    for (size_t i = 0; i < g_devices.size(); i++) {
        const Device& d = g_devices[i];
        PadInfo pi{};
        strncpy_s(pi.key, DevKey(i).c_str(), _TRUNCATE);
        // Real name; a second / third pad of the same kind gets " 2" / " 3" so they can be told apart.
        const std::wstring& nm = d.shown.empty() ? d.name : d.shown;
        int same = 1;
        for (size_t j = 0; j < i; j++) if ((g_devices[j].shown.empty() ? g_devices[j].name : g_devices[j].shown) == nm) same++;
        std::string s = Narrow(nm);
        if (same > 1) s += " " + std::to_string(same);
        strncpy_s(pi.name, s.c_str(), _TRUNCATE);
        pi.pad = d.pad;
        pi.player = d.player;
        pi.kind = kPadDevice;
        v.push_back(pi);
    }
    uint32_t mask = g_testMask.load();
    for (int k = 0; k < kMaxPlayers; k++) {
        if (!((mask >> k) & 1)) continue;
        PadInfo pi{};
        _snprintf_s(pi.key, sizeof(pi.key), _TRUNCATE, "TEST%d", k + 1);
        _snprintf_s(pi.name, sizeof(pi.name), _TRUNCATE, "Test pad %d", k + 1);
        uint32_t w = g_testWords[k].load();   // MvC2 bits; menu bits: LK (0x4000) = A, HK (0x2000) = B
        pi.pad = w;
        pi.player = g_testSeat[k];
        pi.kind = kPadTest;
        v.push_back(pi);
    }
    if (g_kbP1) {
        PadInfo pi{};
        strncpy_s(pi.key, "KEYBOARD", _TRUNCATE);
        strncpy_s(pi.name, "Keyboard", _TRUNCATE);
        pi.pad = g_kbWord;
        pi.player = 0;
        pi.kind = kPadKeyboard;
        v.push_back(pi);
    }
    AcquireSRWLockExclusive(&g_padsLock);
    g_pads.swap(v);
    ReleaseSRWLockExclusive(&g_padsLock);
}

// Controllers plugged in / pulled out: Windows tells a hidden message window (WM_DEVICECHANGE), and the poll thread
// re-enumerates then. (TheSplitScreenGuy 2026-12-05, "major stutters": the old check - DirectInput EnumDevices every 3 s - took
// ~120 ms on TheSplitScreenGuy's PC with a real pad attached, so the input thread stalled 7 frames every 3 s.)
std::atomic<bool> g_devChanged{false};
std::atomic<DWORD> g_devChangedAt{0};
LRESULT CALLBACK DevWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DEVICECHANGE && (w == DBT_DEVICEARRIVAL || w == DBT_DEVICEREMOVECOMPLETE || w == DBT_DEVNODES_CHANGED)) {
        g_devChangedAt = GetTickCount();
        g_devChanged = true;
    }
    return DefWindowProcW(h, m, w, l);
}
DWORD WINAPI DevWatchThread(LPVOID) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = DevWndProc; wc.hInstance = g_inst; wc.lpszClassName = L"PartyDevWatch";
    RegisterClassW(&wc);
    HWND wnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, g_inst, nullptr);
    if (!wnd) { Logf("input: device watch window failed (%lu)", GetLastError()); return 0; }
    DEV_BROADCAST_DEVICEINTERFACE_W f{};
    f.dbcc_size = sizeof(f); f.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    HDEVNOTIFY hn = RegisterDeviceNotificationW(wnd, &f, DEVICE_NOTIFY_WINDOW_HANDLE | DEVICE_NOTIFY_ALL_INTERFACE_CLASSES);
    Logf("input: watching for controllers plugged in / out (%s)", hn ? "device notifications" : "DEVNODES only");
    while (!g_stop) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 250, QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    if (hn) UnregisterDeviceNotification(hn);
    DestroyWindow(wnd);
    return 0;
}

DWORD WINAPI PollThread(LPVOID) {
    timeBeginPeriod(1);
    DWORD lastEnum = GetTickCount();
    while (!g_stop) {
        CheckSeatKeys();
        PollTestChannel();
        bool anyLost = false;
        if (g_assignDirty.exchange(false)) AssignPlayers();
        for (auto& d : g_devices) PollDevice(d);
        PollXInput();
        g_kbWord = g_kbP1 ? KeyboardWord() : 0;
        for (auto& d : g_devices) d.pad = d.ok ? PadWord(d, d.player >= 0 ? g_cfg.players[d.player].map : Mapping{}) : 0;
        PublishPads();
        for (size_t di = 0; di < g_devices.size(); di++) {
            Device& d = g_devices[di];
            if (d.player < 0) continue;
            if (d.ok) {
                const Mapping& m = g_cfg.players[d.player].map;
                uint32_t pad = d.pad;
                uint32_t own[12];
                const bool hasOwn = FindOwn(SeatKey(d.player), own) || FindOwn(DevKey(di), own);
                if (hasOwn != g_playerOwn[d.player] || (hasOwn && memcmp(own, g_playerRow[d.player], sizeof(own)))) {
                    AcquireSRWLockExclusive(&g_ownLock);
                    g_playerOwn[d.player] = hasOwn;
                    if (hasOwn) memcpy(g_playerRow[d.player], own, sizeof(own));
                    ReleaseSRWLockExclusive(&g_ownLock);
                }
                uint32_t w = hasOwn ? ApplyRow(pad, own) : ApplyLayout(pad, m.layoutRow);
                LogPresses(d.player, g_words[d.player].load(), w);
                g_words[d.player] = w;
                g_raw[d.player] = pad;
                g_start[d.player] = (pad & kPadStart) != 0;
                // Right stick (XInput: y points up; DirectInput Xbox pads: lRy points down).
                int ry = 0, rx = 0;
                if (d.xi >= 0 && g_xOk[d.xi]) {
                    SHORT v = g_x[d.xi].pad.ry; ry = v > 16000 ? -1 : v < -16000 ? 1 : 0;
                    SHORT h = g_x[d.xi].pad.rx; rx = h > 16000 ? 1 : h < -16000 ? -1 : 0;
                } else {
                    LONG v = d.state.lRy; ry = v < -16000 ? -1 : v > 16000 ? 1 : 0;
                    LONG h = d.state.lRx; rx = h > 16000 ? 1 : h < -16000 ? -1 : 0;
                }
                g_rstickY[d.player] = ry;
                g_rstickX[d.player] = rx;
            } else {
                g_words[d.player] = 0;
                g_raw[d.player] = 0;
                g_rstickY[d.player] = 0;
                g_rstickX[d.player] = 0;
                anyLost = true;
            }
        }
        // Every 3 s: re-enumerate if a controller was lost or the number of attached controllers changed.
        // Re-enumerate (slow: ~120 ms with a real pad) only when Windows reported a device change (after 400 ms of
        // quiet: plugging in sends several), or - at most every 3 s - while a seated controller isn't answering.
        const DWORD now = GetTickCount();
        const bool changed = g_devChanged && now - g_devChangedAt > 400;
        if (changed || (anyLost && now - lastEnum > 3000)) {
            g_devChanged = false;
            LARGE_INTEGER q0, q1, qf; QueryPerformanceCounter(&q0);
            Enumerate();
            QueryPerformanceCounter(&q1); QueryPerformanceFrequency(&qf);
            Logf("input: controllers re-checked (%s) in %.1f ms", changed ? "device change" : "a controller lost",
                 double(q1.QuadPart - q0.QuadPart) * 1000.0 / double(qf.QuadPart));
            lastEnum = GetTickCount();
        }
        Sleep(1);
    }
    timeEndPeriod(1);
    return 0;
}

int ReadInt(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, int def) {
    return (int)GetPrivateProfileIntW(sec, key, def, ini.c_str());
}

const char* kDefaultIni =
    "; MvC2 Party Mode configuration\r\n"
    "; mode: off | direct | party   (F9 in game cycles through them)\r\n"
    "; F5 / F6 in game: move the P1-side / P2-side controller to the next seat (1->3->5 / 2->4->6)\r\n"
    ";   direct = player 1 controls P1, player 2 controls P2 (test mode)\r\n"
    ";   party  = 3 players per side; whoever picked the point character controls it,\r\n"
    ";            teammates call their assist with their A1/A2 buttons\r\n"
    "; Teams: P1 side = players 1, 3, 5 (1st/2nd/3rd pick); P2 side = players 2, 4, 6.\r\n"
    ";\r\n"
    "; device: blank = next free controller, #n = n-th controller (see padprobe), or part of its name\r\n"
    "; Buttons follow the collection's own Controller Settings (pause menu). layout = which of its\r\n"
    ";   player tabs (1-4) a player uses; players 5/6 default to tabs 3/4 (their team's).\r\n"
    "; Pads are read as Xbox pads (with Steam Input every controller is one).\r\n"
    "\r\n[general]\r\nmode=party\r\n";

}  // namespace

Config LoadConfig(const std::wstring& dir, std::wstring* mode, std::wstring* log) {
    std::wstring ini = dir + L"\\party.ini";
    if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES) {
        HANDLE f = CreateFileW(ini.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            std::string text = kDefaultIni;
            for (int p = 1; p <= kMaxPlayers; p++) {
                char sec[256];
                _snprintf_s(sec, sizeof(sec), _TRUNCATE,
                            "\r\n[player%d]\r\ndevice=\r\nlayout=%d\r\ndeadzone=12000\r\nhat=1\r\nstick=1\r\n", p,
                            p <= 4 ? p : p - 2);
                text += sec;
            }
            DWORD w;
            WriteFile(f, text.data(), (DWORD)text.size(), &w, nullptr);
            CloseHandle(f);
            if (log) *log = L"wrote default party.ini";
        }
    }
    Config c;
    wchar_t buf[256];
    GetPrivateProfileStringW(L"general", L"mode", L"party", buf, 256, ini.c_str());
    if (mode) *mode = buf;
    for (int p = 0; p < kMaxPlayers; p++) {
        wchar_t sec[16];
        swprintf_s(sec, L"player%d", p + 1);
        GetPrivateProfileStringW(sec, L"device", L"", buf, 256, ini.c_str());
        c.players[p].device = buf;
        Mapping& m = c.players[p].map;
        // layout = the collection's Controller Settings tab (1..4) this player's buttons follow.
        int def = p < 4 ? p + 1 : p - 1;   // P5 -> P3's tab, P6 -> P4's (same team) until they get their own
        int tab = ReadInt(ini, sec, L"layout", def);
        m.layoutRow = (tab >= 1 && tab <= 4 ? tab : def) - 1;
        m.deadzone = ReadInt(ini, sec, L"deadzone", m.deadzone);
        m.useHat = ReadInt(ini, sec, L"hat", 1) != 0;
        m.useStick = ReadInt(ini, sec, L"stick", 1) != 0;
    }
    g_ini = ini;
    // Controllers screen assignment from the last session.
    int n = ReadInt(ini, L"assign", L"n", -1);
    if (n >= 0) {
        AcquireSRWLockExclusive(&g_assignLock);
        g_assign.clear();
        for (int i = 0; i < n && i < 64; i++) {
            wchar_t k[16];
            swprintf_s(k, L"k%d", i);
            GetPrivateProfileStringW(L"assign", k, L"", buf, 256, ini.c_str());
            swprintf_s(k, L"p%d", i);
            int pl = (int)GetPrivateProfileIntW(L"assign", k, -1, ini.c_str());
            if (buf[0]) g_assign.push_back({Narrow(buf), pl >= 0 && pl < kMaxPlayers ? pl : -1});
        }
        g_assignOn = true;
        g_kbP1 = ReadInt(ini, L"assign", L"kb", 0) != 0;
        ReleaseSRWLockExclusive(&g_assignLock);
    }
    // [buttons]: controllers' own layouts (<key>=12 comma-separated actions).
    {
        std::vector<wchar_t> sec(16384);
        DWORD len = GetPrivateProfileSectionW(L"buttons", sec.data(), (DWORD)sec.size(), ini.c_str());
        AcquireSRWLockExclusive(&g_ownLock);
        g_own.clear();
        for (const wchar_t* s = sec.data(); len && *s; s += wcslen(s) + 1) {
            const wchar_t* eq = wcschr(s, L'=');
            if (!eq) continue;
            OwnRow o{Narrow(std::wstring(s, eq)), {}};
            int n = 0;
            for (const wchar_t* q = eq + 1; *q && n < 12; n++) {
                o.row[n] = (uint32_t)wcstoul(q, nullptr, 10);
                const wchar_t* c = wcschr(q, L',');
                if (!c) { n++; break; }
                q = c + 1;
            }
            if (n == 12) g_own.push_back(o);
        }
        ReleaseSRWLockExclusive(&g_ownLock);
    }
    // [keyboard] overrides for "P1 = Keyboard": a letter / digit or a virtual-key code (0x70 = F1).
    for (auto& kb : g_keys) {
        GetPrivateProfileStringW(L"keyboard", kb.name, L"", buf, 256, ini.c_str());
        if (!buf[0]) continue;
        if (buf[1] == 0) kb.vk = (int)towupper(buf[0]);
        else kb.vk = (int)wcstol(buf, nullptr, 0);
    }
    return c;
}

bool Start(HINSTANCE inst, const Config& cfg, void (*log)(const char*)) {
    if (g_thread) return true;
    g_inst = inst;
    g_cfg = cfg;
    g_log = log;
    for (int p = 0; p < kMaxPlayers; p++) { g_words[p] = 0; g_connected[p] = false; g_start[p] = false; g_rstickY[p] = 0; g_raw[p] = 0; g_testSeat[p] = p; }
    if (FAILED(DirectInput8Create(inst, DIRECTINPUT_VERSION, IID_IDirectInput8W, reinterpret_cast<void**>(&g_di), nullptr))) {
        Logf("DirectInput8Create failed");
        return false;
    }
    Enumerate();
    g_thread = CreateThread(nullptr, 0, PollThread, nullptr, 0, nullptr);
    g_watch = CreateThread(nullptr, 0, DevWatchThread, nullptr, 0, nullptr);
    return g_thread != nullptr;
}

void Stop() {
    g_stop = true;
    if (g_thread) { WaitForSingleObject(g_thread, 500); CloseHandle(g_thread); g_thread = nullptr; }
    if (g_watch) { WaitForSingleObject(g_watch, 500); CloseHandle(g_watch); g_watch = nullptr; }
    ReleaseAll();
    if (g_di) { g_di->Release(); g_di = nullptr; }
}

// Virtual-player remap (game thread only): while set, player p reads real player g_remap[p] (-1 = absent).
bool g_remapOn = false;
int g_remap[kMaxPlayers] = {0, 1, 2, 3, 4, 5};
int Real(int p) {
    if (p < 0 || p >= kMaxPlayers) return -1;
    return g_remapOn ? g_remap[p] : p;
}

uint32_t TestWordFor(int p) {     // simulated players seated at p
    uint32_t w = 0, mask = g_testMask.load();
    for (int k = 0; k < kMaxPlayers; k++)
        if (((mask >> k) & 1) && g_testSeat[k] == p) w |= g_testWords[k].load();
    return w;
}
bool TestAt(int p) {
    uint32_t mask = g_testMask.load();
    for (int k = 0; k < kMaxPlayers; k++)
        if (((mask >> k) & 1) && g_testSeat[k] == p) return true;
    return false;
}

constexpr uint32_t kOneMask = kOneSpecial | kOneHyper;
uint32_t FullWord(int p) {
    p = Real(p);
    if (p < 0 || p >= kMaxPlayers || DirectorMuted(p)) return 0;
    uint32_t w = g_words[p].load() | TestWordFor(p);
    if (p == 0 && g_kbP1) w |= g_kbWord.load() & ~0x0008u;
    return w;
}
uint32_t Word(int p) { return FullWord(p) & ~kOneMask; }
uint32_t OneButton(int p) { return FullWord(p) & kOneMask; }
bool Connected(int p) {
    p = Real(p);
    return (p >= 0 && p < kMaxPlayers) && !DirectorMuted(p) && (g_connected[p].load() || TestAt(p) || (p == 0 && g_kbP1));
}
bool StartPressed(int p) {
    p = Real(p);
    return (p >= 0 && p < kMaxPlayers) && !DirectorMuted(p) && (g_start[p].load() || (p == 0 && g_kbP1 && (g_kbWord.load() & 0x0008)));
}

void SetDirector(const char* key) {
    AcquireSRWLockExclusive(&g_assignLock);
    g_directorKey = key ? key : "";
    g_directorOn = !g_directorKey.empty();
    ReleaseSRWLockExclusive(&g_assignLock);
    g_assignDirty = true;
    if (key) Logf("controllers: %s runs the select as player 1, every fighter is a CPU", key);
}
void SetSession(bool on) { InterlockedExchange(&g_session, on ? 1 : 0); }
void SetDirectorLive(bool live) { g_directorLive = live; }
bool DirectorOn() { return g_directorOn.load(); }

uint32_t Pad(int p) {
    p = Real(p);
    if (p < 0 || p >= kMaxPlayers || DirectorMuted(p)) return 0;
    // Test pads and the keyboard give MvC2 words, which use the pad's bits for X / A / Y / B (LP / LK / HP /
    // HK); LB is 0x0100 there too (unused by MvC2).
    uint32_t w = g_raw[p].load() | TestWordFor(p);
    if (p == 0 && g_kbP1) w |= g_kbWord.load();
    return w & ~kOneMask;
}
uint32_t PadBits(int p, uint32_t padMask) {
    p = Real(p);
    if (p < 0 || p >= kMaxPlayers) return 0;
    uint32_t own[12];
    bool hasOwn = false;
    AcquireSRWLockShared(&g_ownLock);
    if (g_playerOwn[p] && g_connected[p].load()) { memcpy(own, g_playerRow[p], sizeof(own)); hasOwn = true; }
    ReleaseSRWLockShared(&g_ownLock);
    uint32_t w = (hasOwn ? ApplyRow(padMask, own) : ApplyLayout(padMask, g_cfg.players[p].map.layoutRow)) & ~(0xF0u | kOneMask);
    if (TestAt(p) || (p == 0 && g_kbP1)) w |= padMask;
    return w;
}

int SeatOf(const char* key) {   // -1 = not playing
    int player = -1;
    AcquireSRWLockShared(&g_padsLock);
    for (const auto& p : g_pads) if (!strcmp(p.key, key)) player = p.player;
    ReleaseSRWLockShared(&g_padsLock);
    return player;
}
bool OwnLayout(const char* key, uint32_t row[12]) {
    if (!key) return false;
    const int seat = SeatOf(key);
    return (seat >= 0 && FindOwn(SeatKey(seat), row)) || FindOwn(key, row);
}

void LayoutFor(const char* key, uint32_t row[12]) {
    if (OwnLayout(key, row)) return;
    int player = -1;
    AcquireSRWLockShared(&g_padsLock);
    for (const auto& p : g_pads) if (!strcmp(p.key, key)) player = p.player;
    ReleaseSRWLockShared(&g_padsLock);
    TabRow(player >= 0 && player < kMaxPlayers ? g_cfg.players[player].map.layoutRow : 0, row);
}

int LayoutTab(const char* key) {
    int player = -1;
    AcquireSRWLockShared(&g_padsLock);
    for (const auto& p : g_pads) if (!strcmp(p.key, key)) player = p.player;
    ReleaseSRWLockShared(&g_padsLock);
    return player >= 0 && player < kMaxPlayers ? g_cfg.players[player].map.layoutRow : 0;
}

static bool StoreRow(const char* key, const uint32_t* row) {
    AcquireSRWLockExclusive(&g_ownLock);
    auto it = std::find_if(g_own.begin(), g_own.end(), [&](const OwnRow& o) { return o.key == key; });
    if (row) {
        if (it == g_own.end()) { g_own.push_back({key, {}}); it = g_own.end() - 1; }
        memcpy(it->row, row, sizeof(it->row));
    } else if (it != g_own.end()) {
        g_own.erase(it);
    }
    ReleaseSRWLockExclusive(&g_ownLock);
    if (g_ini.empty()) return false;
    wchar_t k[64], v[160] = L"";
    swprintf_s(k, L"%hs", key);
    if (row)
        for (int i = 0; i < 12; i++) { wchar_t n[16]; swprintf_s(n, i ? L",%u" : L"%u", row[i]); wcscat_s(v, n); }
    return WritePrivateProfileStringW(L"buttons", k, row ? v : nullptr, g_ini.c_str()) != FALSE;
}
void SetOwnLayout(const char* key, const uint32_t* row) {
    if (!key || !key[0]) return;
    const int seat = SeatOf(key);
    uint32_t old[12];
    if (seat >= 0 && FindOwn(SeatKey(seat), old)) StoreRow(SeatKey(seat).c_str(), nullptr);
    StoreRow(key, row);
    Logf("buttons: %s %s", key, row ? "has its own layout now" : "follows the Controller Settings tab again");
}
bool PlayerLayout(int seat, uint32_t row[12]) { return seat >= 0 && seat < kMaxPlayers && FindOwn(SeatKey(seat), row); }
bool SetPlayerLayout(int seat, const uint32_t* row) {
    if (seat < 0 || seat >= kMaxPlayers) return false;
    if (!row) {
        PadInfo pads[24];
        const int n = Pads(pads, 24);
        uint32_t old[12];
        for (int i = 0; i < n; i++) if (pads[i].player == seat && FindOwn(pads[i].key, old)) StoreRow(pads[i].key, nullptr);
    }
    const bool ok = StoreRow(SeatKey(seat).c_str(), row);
    Logf("buttons: player %d %s (editor)", seat + 1, row ? "has their own layout now" : "follows the Controller Settings tab again");
    return ok;
}
std::string ControlsJson() {
    PadInfo pads[24];
    const int n = Pads(pads, 24);
    std::string s = "{\"live\":true,\"players\":[";
    for (int p = 0; p < kMaxPlayers; p++) {
        std::string name;
        uint32_t held = 0, row[12];
        const char* key = nullptr;
        for (int i = 0; i < n; i++) if (pads[i].player == p) {
            key = pads[i].key; held = pads[i].pad; name.clear();
            for (const char* c = pads[i].name; *c; c++) if (*c >= 32 && *c < 127 && *c != '"' && *c != '\\') name += *c;
        }
        const char* from = "game";
        if (PlayerLayout(p, row)) from = "player";
        else if (key && FindOwn(key, row)) from = "controller";
        else TabRow(g_cfg.players[p].map.layoutRow, row);
        s += std::string(p ? "," : "") + "{\"on\":" + (key ? "true" : "false") + ",\"pad\":\"" + name + "\",\"held\":" + std::to_string(held) +
             ",\"from\":\"" + from + "\",\"tab\":" + std::to_string(g_cfg.players[p].map.layoutRow + 1) + ",\"row\":[";
        for (int k = 0; k < 12; k++) s += (k ? "," : "") + std::to_string(row[k] & 0xFFFF);
        s += "]}";
    }
    return s + "]}";
}

int Pads(PadInfo* out, int max) {
    AcquireSRWLockShared(&g_padsLock);
    int n = 0;
    for (const auto& p : g_pads) { if (n >= max) break; out[n++] = p; }
    ReleaseSRWLockShared(&g_padsLock);
    return n;
}

void SaveAssignment() {   // party.ini [assign]: kb=0/1, n=count, k<i>=<key>, p<i>=<player or -1>
    if (g_ini.empty()) return;
    const wchar_t* f = g_ini.c_str();
    WritePrivateProfileStringW(L"assign", nullptr, nullptr, f);   // drop the old section
    WritePrivateProfileStringW(L"assign", L"kb", g_kbP1 ? L"1" : L"0", f);
    int n = 0;
    for (const auto& e : g_assign) {
        if (e.key.compare(0, 4, "TEST") == 0) continue;   // test pads are not remembered
        wchar_t k[16], v[64];
        swprintf_s(k, L"k%d", n);
        swprintf_s(v, L"%hs", e.key.c_str());
        WritePrivateProfileStringW(L"assign", k, v, f);
        swprintf_s(k, L"p%d", n);
        swprintf_s(v, L"%d", e.player);
        WritePrivateProfileStringW(L"assign", k, v, f);
        n++;
    }
    wchar_t v[16];
    swprintf_s(v, L"%d", n);
    WritePrivateProfileStringW(L"assign", L"n", v, f);
}

void ApplyAssignment(const char (*keys)[48], const int* players, int n, bool kbP1, bool save) {   // save = false: this time only (a tournament's slots)
    std::vector<std::string> attached;
    AcquireSRWLockShared(&g_padsLock);
    for (const auto& p : g_pads) attached.push_back(p.key);
    ReleaseSRWLockShared(&g_padsLock);
    AcquireSRWLockExclusive(&g_assignLock);
    // e184: a tournament's seats are for that time only. The usual ones wait here, so a controller that is off afterwards is saved
    // with its own seat, not the tournament's.
    static std::vector<AssignEntry> usual;
    static bool haveUsual = false;
    if (!save && !haveUsual) { usual = g_assign; haveUsual = true; }
    if (save && haveUsual) { g_assign.swap(usual); usual.clear(); haveUsual = false; }
    // Keep pads the screen didn't list but that are remembered and unplugged now, unless their seat is
    // reused (an attached pad that isn't listed left with Select + Start: forgotten).
    std::vector<AssignEntry> next;
    for (int i = 0; i < n; i++) if (strcmp(keys[i], "KEYBOARD") != 0) next.push_back({keys[i], players[i]});
    for (const auto& e : g_assign) {
        if (std::find(attached.begin(), attached.end(), e.key) != attached.end()) continue;
        bool listed = false, seatUsed = false;
        for (const auto& x : next) { if (x.key == e.key) listed = true; if (e.player >= 0 && x.player == e.player) seatUsed = true; }
        if (!listed && !seatUsed && e.key.compare(0, 4, "TEST") != 0) next.push_back(e);
    }
    g_assign.swap(next);
    g_assignOn = true;
    g_kbP1 = kbP1;
    g_seats.clear();   // F5 / F6 overrides are replaced by the screen
    if (save) SaveAssignment();
    ReleaseSRWLockExclusive(&g_assignLock);
    g_assignDirty = true;
    std::string s = "controllers screen:";
    for (int i = 0; i < n; i++) s += std::string(" ") + keys[i] + "=" + (players[i] >= 0 ? std::to_string(players[i] + 1) : "-");
    if (kbP1) s += " (keyboard = player 1)";
    Logf("%s", s.c_str());
}

bool AssignmentSaved() {
    AcquireSRWLockShared(&g_assignLock);
    bool on = g_assignOn;
    ReleaseSRWLockShared(&g_assignLock);
    return on;
}

std::vector<std::pair<std::string, int>> SavedSeats() {
    std::vector<std::pair<std::string, int>> r;
    AcquireSRWLockShared(&g_assignLock);
    if (g_assignOn) for (const auto& e : g_assign) r.push_back({e.key, e.player});
    ReleaseSRWLockShared(&g_assignLock);
    return r;
}
bool SavedSeat(const char* key, int* player) {
    AcquireSRWLockShared(&g_assignLock);
    bool ok = g_assignOn && LookupSeat(key, player);
    ReleaseSRWLockShared(&g_assignLock);
    return ok;
}

bool KeyboardP1() { return g_kbP1; }
int RightStickY(int p) { p = Real(p); return (p >= 0 && p < kMaxPlayers) ? g_rstickY[p].load() : 0; }
int RightStickX(int p) { p = Real(p); return (p >= 0 && p < kMaxPlayers) ? g_rstickX[p].load() : 0; }

void SetRemap(const int* map) {
    g_remapOn = map != nullptr;
    if (map) for (int i = 0; i < kMaxPlayers; i++) g_remap[i] = map[i];
}
int RealPlayer(int p) { return Real(p); }

// ---- probe support (used by the standalone padprobe tool; single-threaded there) ----
bool ProbeInit(HINSTANCE inst, void (*log)(const char*)) {
    g_log = log;
    g_cfg = Config{};
    if (FAILED(DirectInput8Create(inst, DIRECTINPUT_VERSION, IID_IDirectInput8W, reinterpret_cast<void**>(&g_di), nullptr)))
        return false;
    Enumerate();
    return true;
}
int DeviceCount() { return (int)g_devices.size(); }
std::string DeviceName(int i) { return (i >= 0 && i < (int)g_devices.size()) ? Narrow(g_devices[i].name) : ""; }
void PollAllForProbe() { for (auto& d : g_devices) PollDevice(d); }
bool RawState(int i, uint32_t* btn, int* hat, long* x, long* y) {
    if (i < 0 || i >= (int)g_devices.size() || !g_devices[i].ok) return false;
    const auto& s = g_devices[i].state;
    uint32_t b = 0;
    for (int k = 0; k < 32; k++) if (s.rgbButtons[k] & 0x80) b |= (1u << k);
    *btn = b;
    *hat = LOWORD(s.rgdwPOV[0]) == 0xFFFF ? -1 : (int)s.rgdwPOV[0];
    *x = s.lX;
    *y = s.lY;
    return true;
}

const std::wstring& IniPath() { return g_ini; }
bool DevKeys() {   // (several threads: a stale answer for a moment is fine)
    static volatile LONG on = 0, readAt = 0, first = 1;
    const LONG now = LONG(GetTickCount());
    if (!g_ini.empty() && (first || now - readAt > 1000)) {
        InterlockedExchange(&readAt, now);
        const LONG v = GetPrivateProfileIntW(L"debug", L"devKeys", 0, g_ini.c_str()) != 0 ? 1 : 0;
        const LONG was = InterlockedExchange(&on, v);
        if (InterlockedExchange(&first, 0) || was != v) Logf("testing keys (F3 - F10): %s", v ? "on" : "off");
    }
    return on != 0;
}

}  // namespace input
