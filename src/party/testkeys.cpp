#include "testkeys.h"
#include <windows.h>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace testkeys {
namespace {

void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char b[300];
    va_list ap; va_start(ap, fmt); _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, ap); va_end(ap);
    g_log(b);
}

// The collection's pad manager (NOTES "sPad" / "Input pipeline"): global sAppPad instance, its per-frame update
// (copies the 5 pads' On / Old / Trg / Rel / Chg / Rep words into obj + 0xF14 + word * 0x14 + slot * 4) and the
// keyboard -> pad bit table (u32 pairs vk, bit) the menus use for keys.
constexpr uintptr_t kPadInst = 0x142EBBF58, kUpdate = 0x140056C30, kKeyTable = 0x140A4FB00;
using UpdFn = void (*)(int64_t);
UpdFn g_orig = nullptr;
bool g_installed = false;

std::atomic<uint32_t> g_held[8];   // vk bitmap held by the script
std::atomic<bool> g_busy{false};
std::atomic<bool> g_spoof{false};   // test focus (SetFocus)
uint32_t g_prev = 0;

// A single key tap from the mod itself (testkeys::Tap: players 3-6 open the pause menu with F2's pad bit).
std::atomic<int> g_tapVk{0};
std::atomic<uint64_t> g_tapUntil{0};
bool IsHeld(int vk) {
    if (vk > 0 && vk == g_tapVk.load() && GetTickCount64() < g_tapUntil.load()) return true;
    return vk > 0 && vk < 256 && ((g_held[vk >> 5].load() >> (vk & 31)) & 1);
}

uint32_t PadBits() {
    uint32_t any = 0;
    for (auto& w : g_held) any |= w.load();
    if (!any && !(g_tapVk.load() && GetTickCount64() < g_tapUntil.load())) return 0;
    uint32_t bits = 0;
    bool found[256] = {};
    __try {
        const uint32_t* t = reinterpret_cast<const uint32_t*>(kKeyTable);
        for (int i = 0; i < 0x19; i++) {
            const uint32_t vk = t[i * 2], b = t[i * 2 + 1];
            if (vk >= 256) break;
            if (IsHeld(int(vk))) { bits |= b; found[vk] = true; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    // keys the table doesn't have: the decide / cancel / d-pad bits (sPad mDecideButton 0x4000, mCancelButton 0x2000)
    struct { int vk; uint32_t b; } fb[] = {{VK_RETURN, 0x4000}, {VK_ESCAPE, 0x2000}, {VK_UP, 0x10}, {VK_RIGHT, 0x20}, {VK_DOWN, 0x40}, {VK_LEFT, 0x80}};
    for (auto& f : fb) if (IsHeld(f.vk) && !found[f.vk]) bits |= f.b;
    return bits;
}

// The keyboard as the menus read it (sKeyboard [0x142EBD830]: bitmaps held +0x138, previous +0x158, pressed +0x178,
// 8 dwords of 32 keys, one 0x8C0-byte block per keyboard): the title's "PRESS Enter" reads these. They are NOT written
// here: the keyboard update (FUN_1402b0a50) copies held -> previous before it reads the device, so keys ORed into
// "held" read as already down next frame and never count as pressed. The keys go in at the source instead (the
// DirectInput / GetAsyncKeyState hooks below).
std::atomic<uint32_t> g_calls{0};

// The keyboard at its source (decompiled FUN_1402b0f80): the game's DirectInput keyboard device - Poll (vtable 25),
// Acquire on failure (unfocused: DIERR_OTHERAPPHASPRIO -> no keys read at all), GetDeviceState (vtable 9, 256 DIK
// bytes). While a script holds keys, Poll on that device says DI_OK and GetDeviceState adds the held keys, whether
// the game has focus or not; otherwise both are untouched.
using PollFn = HRESULT(STDMETHODCALLTYPE*)(void*);
using GdsFn = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, void*);
void* g_kbDev = nullptr;
PollFn g_origPoll = nullptr;
GdsFn g_origGds = nullptr;
bool g_diDone = false;
bool AnyHeld() { for (auto& w : g_held) if (w.load()) return true; return false; }
int Dik(int vk) {
    switch (vk) {
    case VK_RETURN: return 0x1C; case VK_ESCAPE: return 0x01; case VK_UP: return 0xC8; case VK_DOWN: return 0xD0;
    case VK_LEFT: return 0xCB; case VK_RIGHT: return 0xCD; case VK_BACK: return 0x0E; case VK_TAB: return 0x0F;
    case VK_SPACE: return 0x39; case VK_INSERT: return 0xD2; case VK_F11: return 0x57; case VK_F12: return 0x58;
    case VK_SHIFT: return 0x2A; case VK_CONTROL: return 0x1D;
    }
    return int(MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_VSC)) & 0xFF;
}
// Every DirectInput device shares its class's function table (one for the A interface, one for W), so the mod makes
// its own keyboard device once to find them and hooks Poll / GetDeviceState there. The game's keyboard is told apart
// by its 256-byte state reads; while a script holds keys, Poll says DI_OK (so the game reads the keyboard even when
// it isn't in front) and 256-byte reads get the held keys added.
template <int N> HRESULT STDMETHODCALLTYPE HookPollT(void* self);
template <int N> HRESULT STDMETHODCALLTYPE HookGdsT(void* self, DWORD cb, void* data);
PollFn g_polls[2] = {}; GdsFn g_gdss[2] = {};
template <int N> HRESULT STDMETHODCALLTYPE HookPollT(void* self) {
    const HRESULT r = g_polls[N](self);
    return AnyHeld() ? S_OK : r;
}
std::atomic<uint32_t> g_gds256{0}, g_gdsAll{0}, g_gaks{0};
template <int N> HRESULT STDMETHODCALLTYPE HookGdsT(void* self, DWORD cb, void* data) {
    HRESULT r = g_gdss[N](self, cb, data);
    g_gdsAll.fetch_add(1); if (cb == 256) g_gds256.fetch_add(1);
    if (cb != 256 || !data || !AnyHeld()) return r;
    uint8_t* d = static_cast<uint8_t*>(data);
    if (FAILED(r)) memset(d, 0, 256);
    for (int vk = 1; vk < 256; vk++) if (IsHeld(vk)) { const int k = Dik(vk); if (k > 0 && k < 256) d[k] = 0x80; }
    return S_OK;
}
void HookTable(void** vt, int n, PVOID poll, PVOID gds) {
    DWORD old = 0;
    if (!VirtualProtect(&vt[9], sizeof(void*) * 17, PAGE_READWRITE, &old)) return;
    g_gdss[n] = reinterpret_cast<GdsFn>(vt[9]);
    g_polls[n] = reinterpret_cast<PollFn>(vt[25]);
    InterlockedExchangePointer(&vt[9], gds);
    InterlockedExchangePointer(&vt[25], poll);
    VirtualProtect(&vt[9], sizeof(void*) * 17, old, &old);
}
// The other keyboard path (FUN_1402b0f80 with no DirectInput keyboard): GetAsyncKeyState for all 256 keys, through
// the game's import table (IAT RVA 0x8DB720). Held script keys read as down.
using GaksFn = SHORT(WINAPI*)(int);
GaksFn g_origGaks = nullptr;
SHORT WINAPI HookGaks(int vk) {
    g_gaks.fetch_add(1);
    if (IsHeld(vk)) return SHORT(0x8000);
    return g_origGaks(vk);
}
// Focus as the game sees it (test runs only, POST /api/test/focus/1): the collection pauses its menus and stops
// reading the keyboard unless GetForegroundWindow / GetFocus name its window. While on, both answer the game's
// main window (through its import table: IAT RVA 0x8DB5C0 / 0x8DB5A0); off (the default) they are untouched.
HWND g_gameWnd = nullptr;
using HwndFn = HWND(WINAPI*)();
HwndFn g_origFg = nullptr, g_origFocus = nullptr;
BOOL CALLBACK FindMain(HWND w, LPARAM) {
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(w) && !GetWindow(w, GW_OWNER)) { g_gameWnd = w; return FALSE; }
    return TRUE;
}
// The window the game compares against (FUN_140055d40: GetForegroundWindow() == [0x142EBCD00] + 0x148), falling
// back to the process's first visible top-level window.
HWND GameWnd() {
    __try {
        if (const uint8_t* m = *reinterpret_cast<uint8_t* const*>(0x142EBCD00ull))
            if (HWND w = *reinterpret_cast<HWND const*>(m + 0x148)) return w;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (!g_gameWnd || !IsWindow(g_gameWnd)) { g_gameWnd = nullptr; EnumWindows(FindMain, 0); }
    return g_gameWnd;
}
HWND WINAPI HookFg() { if (g_spoof.load()) if (HWND w = GameWnd()) return w; return g_origFg(); }
HWND WINAPI HookFocus() { if (g_spoof.load()) if (HWND w = GameWnd()) return w; return g_origFocus(); }
void HookIat(uintptr_t rva, const char* name, PVOID hook, void** orig) {
    void** slot = reinterpret_cast<void**>(0x140000000ull + rva);
    void* real = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), name));
    __try {
        if (!*slot || *slot == hook) return;   // (another module - e.g. the Steam overlay - may hook it first: chained)
        DWORD old = 0;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return;
        *orig = *slot;
        if (*slot != real) Logf("testkeys: %s import was already hooked (%p): chained", name, *slot);
        InterlockedExchangePointer(slot, hook);
        VirtualProtect(slot, sizeof(void*), old, &old);
        Logf("testkeys: game's %s import hooked (test focus, off until asked)", name);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void InstallGaks() {
    HookIat(0x8DB5C0, "GetForegroundWindow", reinterpret_cast<PVOID>(&HookFg), reinterpret_cast<void**>(&g_origFg));
    HookIat(0x8DB5A0, "GetFocus", reinterpret_cast<PVOID>(&HookFocus), reinterpret_cast<void**>(&g_origFocus));    static bool done = false;
    if (done) return;
    done = true;
    void** slot = reinterpret_cast<void**>(0x140000000ull + 0x8DB720);
    void* real = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetAsyncKeyState"));
    __try {
        if (*slot != real) { Logf("testkeys: IAT GetAsyncKeyState slot holds %p, not %p: left alone", *slot, real); return; }
        DWORD old = 0;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return;
        g_origGaks = reinterpret_cast<GaksFn>(real);
        InterlockedExchangePointer(slot, reinterpret_cast<PVOID>(&HookGaks));
        VirtualProtect(slot, sizeof(void*), old, &old);
        Logf("testkeys: game's GetAsyncKeyState import hooked");
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void InstallDi() {
    InstallGaks();    if (g_diDone) return;
    g_diDone = true;
    HMODULE di = LoadLibraryW(L"dinput8.dll");
    using CreateFn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, void**, void*);
    auto create = di ? reinterpret_cast<CreateFn>(GetProcAddress(di, "DirectInput8Create")) : nullptr;
    if (!create) { Logf("testkeys: DirectInput8Create not found"); return; }
    static const GUID kIidA = {0xBF798030, 0x483A, 0x4DA2, {0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00}};
    static const GUID kIidW = {0xBF798031, 0x483A, 0x4DA2, {0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00}};
    static const GUID kSysKeyboard = {0x6F1D2B61, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
    void** seen[2] = {};
    for (int n = 0; n < 2; n++) {
        void* dinput = nullptr;
        if (FAILED(create(GetModuleHandleW(nullptr), 0x0800, n ? kIidW : kIidA, &dinput, nullptr)) || !dinput) continue;
        void** ivt = *reinterpret_cast<void***>(dinput);
        using CreateDevFn = HRESULT(STDMETHODCALLTYPE*)(void*, REFGUID, void**, void*);
        using RelFn = ULONG(STDMETHODCALLTYPE*)(void*);
        void* dev = nullptr;
        if (SUCCEEDED(reinterpret_cast<CreateDevFn>(ivt[3])(dinput, kSysKeyboard, &dev, nullptr)) && dev) {
            void** vt = *reinterpret_cast<void***>(dev);
            if (vt != seen[0]) {
                seen[n] = vt;
                HookTable(vt, n, n ? reinterpret_cast<PVOID>(&HookPollT<1>) : reinterpret_cast<PVOID>(&HookPollT<0>),
                          n ? reinterpret_cast<PVOID>(&HookGdsT<1>) : reinterpret_cast<PVOID>(&HookGdsT<0>));
                Logf("testkeys: DirectInput %c device table hooked (Poll / GetDeviceState)", n ? 'W' : 'A');
            }
            reinterpret_cast<RelFn>((*reinterpret_cast<void***>(dev))[2])(dev);
        }
        reinterpret_cast<RelFn>(ivt[2])(dinput);
    }
}
// The game's own "window active" flag (FUN_1402b0a50 reads the keyboard only while [0x142EBCD00] + 0x2985 is set;
// the window code clears it when the game loses focus, which also pauses the menus): held on while test focus is.
constexpr uintptr_t kMainInst = 0x142EBCD00;
// Test focus switches itself off 2 minutes after the last test command (each gamectl keys turns it on again), so
// a test that stops half way never leaves the game thinking it is in front; the flag then goes back to the truth.
std::atomic<ULONGLONG> g_spoofUntil{0};
void KeepActive() {
    if (!g_spoof.load()) return;
    uint8_t* m = *reinterpret_cast<uint8_t**>(kMainInst);
    if (GetTickCount64() > g_spoofUntil.load()) {
        g_spoof = false;
        const HWND fg = g_origFg ? g_origFg() : GetForegroundWindow();
        if (m) m[0x2985] = (fg && fg == GameWnd()) ? 1 : 0;
        Logf("testkeys: test focus off (2 minutes without a test command)");
        return;
    }
    if (m) m[0x2985] = 1;
}

void Inject(int64_t obj) {
    g_calls.fetch_add(1);
    KeepActive();
    const uint32_t want = PadBits(), prev = g_prev, trg = want & ~prev, rel = prev & ~want;
    g_prev = want;
    if (!want && !rel) return;
    uint32_t* w = reinterpret_cast<uint32_t*>(obj + 0xF14);   // slot 0 of each word (stride 0x14 bytes = 5 slots)
    w[0] |= want;          // On
    w[5] |= prev;          // Old
    w[10] |= trg;          // Trg
    w[15] |= rel;          // Rel
    w[20] |= trg | rel;    // Chg
    w[25] |= trg;          // Rep (the first press counts as a repeat, as the game does)
}

void Update(int64_t obj) {
    g_orig(obj);
    __try { Inject(obj); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

struct Step { std::vector<int> vks; int waitMs = 0; };
std::vector<Step> g_steps;
int g_hold = 80, g_gap = 250;

int Vk(const std::string& k) {
    static const struct { const char* n; int vk; } names[] = {
        {"Up", VK_UP}, {"Down", VK_DOWN}, {"Left", VK_LEFT}, {"Right", VK_RIGHT}, {"Enter", VK_RETURN}, {"Escape", VK_ESCAPE},
        {"Space", VK_SPACE}, {"Back", VK_BACK}, {"Tab", VK_TAB}, {"Shift", VK_SHIFT}, {"Ctrl", VK_CONTROL}, {"Insert", VK_INSERT},
        {"Minus", VK_OEM_MINUS}, {"Plus", VK_OEM_PLUS}};
    for (auto& n : names) if (_stricmp(k.c_str(), n.n) == 0) return n.vk;
    if (k.size() == 1 && ((k[0] >= 'A' && k[0] <= 'Z') || (k[0] >= '0' && k[0] <= '9'))) return k[0];
    if (k.size() == 1 && k[0] >= 'a' && k[0] <= 'z') return k[0] - 32;
    if ((k[0] == 'F' || k[0] == 'f') && k.size() <= 3) { const int n = atoi(k.c_str() + 1); if (n >= 1 && n <= 12) return VK_F1 + n - 1; }
    return 0;
}
void Set(int vk, bool on) {
    if (vk <= 0 || vk >= 256) return;
    if (on) g_held[vk >> 5].fetch_or(1u << (vk & 31)); else g_held[vk >> 5].fetch_and(~(1u << (vk & 31)));
}

DWORD WINAPI Runner(LPVOID) {
    for (const Step& s : g_steps) {
        g_spoofUntil = GetTickCount64() + 120000 + DWORD(s.waitMs);   // a running script keeps test focus alive
        if (s.vks.empty()) { Sleep(DWORD(s.waitMs)); continue; }
        for (int vk : s.vks) { Set(vk, true); Sleep(15); }
        Sleep(DWORD(g_hold));
        for (int vk : s.vks) Set(vk, false);
        Sleep(DWORD(g_gap));
    }
    for (auto& w : g_held) w = 0;
    Logf("testkeys: script done (menu input update ran %u times; DI state reads %u, 256-byte %u; GetAsyncKeyState %u)", g_calls.load(), g_gdsAll.load(), g_gds256.load(), g_gaks.load());
    g_busy = false;
    return 0;
}

}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }

bool Install() {
    if (g_installed) return true;
    __try {
        const uintptr_t inst = *reinterpret_cast<const uintptr_t*>(kPadInst);
        if (!inst) return false;
        void** vt = *reinterpret_cast<void***>(inst);
        for (int i = 0; i < 80; i++) {
            if (reinterpret_cast<uintptr_t>(vt[i]) != kUpdate) continue;
            DWORD old = 0;
            if (!VirtualProtect(&vt[i], sizeof(void*), PAGE_READWRITE, &old)) return false;
            g_orig = reinterpret_cast<UpdFn>(vt[i]);
            InterlockedExchangePointer(&vt[i], reinterpret_cast<PVOID>(&Update));
            VirtualProtect(&vt[i], sizeof(void*), old, &old);
            g_installed = true;
            const uint32_t* t = reinterpret_cast<const uint32_t*>(kKeyTable);
            char line[400]; int k = 0;
            for (int j = 0; j < 0x19 && t[j * 2] < 256; j++) k += sprintf_s(line + k, sizeof(line) - k, "%02X:%X ", t[j * 2], t[j * 2 + 1]);
            Logf("testkeys: menu input hook on (vtable slot %d); key table %s", i, line);
            InstallDi();
            return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}

bool Start(const std::string& script, int holdMs, int gapMs, std::string* err) {
    if (!g_installed) { *err = "menu input hook not installed yet"; return false; }
    InstallDi();
    bool expect = false;
    if (!g_busy.compare_exchange_strong(expect, true)) { *err = "busy"; return false; }
    g_steps.clear();
    g_hold = holdMs > 0 ? holdMs : 80; g_gap = gapMs >= 0 ? gapMs : 250;
    size_t a = 0;
    while (a <= script.size()) {
        size_t b = script.find(',', a); if (b == std::string::npos) b = script.size();
        std::string tok = script.substr(a, b - a);
        while (!tok.empty() && tok.front() == ' ') tok.erase(0, 1);
        while (!tok.empty() && (tok.back() == ' ' || tok.back() == '\r' || tok.back() == '\n')) tok.pop_back();
        a = b + 1;
        if (tok.empty()) continue;
        Step s;
        if (_strnicmp(tok.c_str(), "wait", 4) == 0) { s.waitMs = atoi(tok.c_str() + 4); g_steps.push_back(s); continue; }
        size_t c = 0;
        while (c <= tok.size()) {
            size_t d = tok.find('+', c); if (d == std::string::npos) d = tok.size();
            const int vk = Vk(tok.substr(c, d - c));
            if (!vk) { *err = "unknown key " + tok.substr(c, d - c); g_busy = false; return false; }
            s.vks.push_back(vk);
            c = d + 1;
        }
        g_steps.push_back(s);
    }
    if (HANDLE t = CreateThread(nullptr, 0, Runner, nullptr, 0, nullptr)) CloseHandle(t);
    else { g_busy = false; *err = "thread"; return false; }
    Logf("testkeys: script (%zu steps): %.200s", g_steps.size(), script.c_str());
    return true;
}

bool Busy() { return g_busy.load(); }
bool Held(int vk) { return IsHeld(vk); }
void Tap(int vk, int ms) { g_tapVk = vk; g_tapUntil = GetTickCount64() + (uint64_t)ms; }
void SetFocus(bool on) {
    g_spoofUntil = GetTickCount64() + 120000;
    const bool was = g_spoof.exchange(on);
    if (was != on) Logf("testkeys: test focus %s", on ? "on" : "off");
}

}  // namespace testkeys
