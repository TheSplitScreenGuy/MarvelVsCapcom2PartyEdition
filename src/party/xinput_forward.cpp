// Forwards the xinput1_3.dll exports to the real System32 DLL so the game keeps working
// while it loads party mode from its own folder.
#include <windows.h>

namespace {
HMODULE g_real = nullptr;
INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;

// Under Wine / Proton (Steam Deck) the launch option xinput1_3=n,b makes every xinput1_3 load native,
// so System32's xinput1_3.dll would be a real Microsoft copy (put there by the DirectX redist), which
// sees no controllers under Linux. Use Wine's builtin XInput under another name instead.
bool RunningOnWine() {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll && GetProcAddress(ntdll, "wine_get_version") != nullptr;
}

HMODULE Self() {
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&Self), &m);
    return m;
}

BOOL CALLBACK LoadReal(PINIT_ONCE, PVOID, PVOID*) {
    if (RunningOnWine()) {
        g_real = LoadLibraryW(L"xinput1_4.dll");
        if (!g_real) g_real = LoadLibraryW(L"xinput9_1_0.dll");
    }
    if (!g_real) {
        wchar_t path[MAX_PATH];
        GetSystemDirectoryW(path, MAX_PATH);
        wcscat_s(path, L"\\xinput1_3.dll");
        g_real = LoadLibraryW(path);
    }
    if (g_real == Self()) g_real = nullptr;   // never forward to ourselves
    return TRUE;
}

FARPROC Real(LPCSTR name) {
    InitOnceExecuteOnce(&g_once, LoadReal, nullptr, nullptr);
    return g_real ? GetProcAddress(g_real, name) : nullptr;
}
}  // namespace

#define FWD(ret, name, sig, args, ordOrName)                                  \
    extern "C" ret WINAPI P_##name sig {                                      \
        using Fn = ret(WINAPI*) sig;                                          \
        static Fn fn = reinterpret_cast<Fn>(Real(ordOrName));                 \
        if (!fn) return (ret)ERROR_DEVICE_NOT_CONNECTED;                      \
        return fn args;                                                       \
    }

FWD(DWORD, XInputGetState, (DWORD i, void* s), (i, s), "XInputGetState")
FWD(DWORD, XInputSetState, (DWORD i, void* v), (i, v), "XInputSetState")
FWD(DWORD, XInputGetCapabilities, (DWORD i, DWORD f, void* c), (i, f, c), "XInputGetCapabilities")
FWD(DWORD, XInputGetDSoundAudioDeviceGuids, (DWORD i, GUID* a, GUID* b), (i, a, b), "XInputGetDSoundAudioDeviceGuids")
FWD(DWORD, XInputGetBatteryInformation, (DWORD i, BYTE t, void* b), (i, t, b), "XInputGetBatteryInformation")
FWD(DWORD, XInputGetKeystroke, (DWORD i, DWORD r, void* k), (i, r, k), "XInputGetKeystroke")
FWD(DWORD, XInputGetStateEx, (DWORD i, void* s), (i, s), reinterpret_cast<LPCSTR>(100))
FWD(DWORD, XInputWaitForGuideButton, (DWORD i, DWORD f, void* p), (i, f, p), reinterpret_cast<LPCSTR>(101))
FWD(DWORD, XInputCancelGuideButtonWait, (DWORD i), (i), reinterpret_cast<LPCSTR>(102))
FWD(DWORD, XInputPowerOffController, (DWORD i), (i), reinterpret_cast<LPCSTR>(103))

extern "C" void WINAPI P_XInputEnable(BOOL enable) {
    using Fn = void(WINAPI*)(BOOL);
    static Fn fn = reinterpret_cast<Fn>(Real("XInputEnable"));
    if (fn) fn(enable);
}
