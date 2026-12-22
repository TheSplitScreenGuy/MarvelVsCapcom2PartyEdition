// dinput8.dll proxy, loaded at process start (the game's exe imports dinput8), long before the mod's main
// DLL (xinput1_3.dll, loaded when the game sets up controllers). Its one job: see the game's Direct3D 11
// device being created, so every shader the game makes can be captured (the main DLL's in-game shaders need
// the exact code / signature of MvC2's sprite shader, which is created before xinput1_3.dll loads).
//
//   - DirectInput: every dinput8 export is forwarded to the real System32\dinput8.dll (loaded on first use).
//   - At load: D3D11CreateDevice / D3D11CreateDeviceAndSwapChain (d3d11.dll exports) are patched with a jump to
//     our hook (the hook puts the original bytes back around the real call). On a new device the device
//     vtable's CreateVertexShader / CreatePixelShader / CreateInputLayout are hooked.
//   - Every shader's bytecode is kept in memory (main DLL asks with PartyEarly_Shader) and saved once to
//     logs\shaders\early_{vs|ps|il}_<hash>.dxbc.
//
// Install: copy dinput8.dll next to the game's exe (src\party\build.ps1 -Install does it). Uninstall: delete it
// (the main mod works without it; only the in-game shaders need it). Steam Deck / Proton: the launch option
// needs dinput8=n,b too:  WINEDLLOVERRIDES="xinput1_3=n,b;dinput8=n,b" %command%
#include <windows.h>
#include <d3d11.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace {

wchar_t g_logDir[MAX_PATH] = {};
CRITICAL_SECTION g_logCs;

// <game>\logs, or on the dev PC the folder named by <game>\party_logdir.txt (one line; build.ps1 -Install writes it,
// the installers never ship it). Same rule as src\party\logdir.h (2026-12-19: no user folder compiled in).
void InitLogDir(HMODULE self) {
    wchar_t game[MAX_PATH] = {};
    GetModuleFileNameW(self, game, MAX_PATH);
    wchar_t* s = wcsrchr(game, L'\\');
    if (s) *s = 0;
    swprintf_s(g_logDir, L"%s\\logs", game);
    wchar_t cfg[MAX_PATH];
    swprintf_s(cfg, L"%s\\party_logdir.txt", game);
    HANDLE f = CreateFileW(cfg, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        char b[1024] = {};
        DWORD n = 0;
        ReadFile(f, b, sizeof(b) - 1, &n, nullptr);
        CloseHandle(f);
        char* t = b;
        if (n >= 3 && (unsigned char)t[0] == 0xEF && (unsigned char)t[1] == 0xBB && (unsigned char)t[2] == 0xBF) t += 3;
        while (*t == ' ' || *t == '\t') t++;
        size_t len = strcspn(t, "\r\n");
        while (len && (t[len - 1] == ' ' || t[len - 1] == '\t' || t[len - 1] == '\\' || t[len - 1] == '/')) len--;
        wchar_t w[MAX_PATH] = {};
        if (len && MultiByteToWideChar(CP_UTF8, 0, t, (int)len, w, MAX_PATH - 1) > 0 &&
            GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES) wcscpy_s(g_logDir, w);
    }
    CreateDirectoryW(g_logDir, nullptr);
}
void Log(const char* fmt, ...) {
    char b[600];
    SYSTEMTIME t;
    GetLocalTime(&t);
    int n = _snprintf_s(b, sizeof(b), _TRUNCATE, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a;
    va_start(a, fmt);
    n += _vsnprintf_s(b + n, sizeof(b) - n, _TRUNCATE, fmt, a);
    va_end(a);
    if (n < 0) n = int(strlen(b));
    if (n < int(sizeof(b)) - 2) { b[n++] = '\r'; b[n++] = '\n'; }
    EnterCriticalSection(&g_logCs);
    wchar_t p[MAX_PATH];
    swprintf_s(p, L"%s\\early.log", g_logDir);
    static bool fresh = true;   // a fresh log every launch (2026-12-21, as party.log)
    HANDLE f = CreateFileW(p, FILE_APPEND_DATA | (fresh ? GENERIC_WRITE : 0), FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           fresh ? CREATE_ALWAYS : OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) fresh = false;
    if (f != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(f, b, DWORD(n), &w, nullptr); CloseHandle(f); }
    LeaveCriticalSection(&g_logCs);
}

// ---- real dinput8 ---------------------------------------------------------------------------------------
HMODULE g_real = nullptr;
FARPROC Real(const char* name) {
    if (!g_real) {
        wchar_t p[MAX_PATH];
        GetSystemDirectoryW(p, MAX_PATH);
        wcscat_s(p, L"\\dinput8.dll");
        g_real = LoadLibraryW(p);
    }
    return g_real ? GetProcAddress(g_real, name) : nullptr;
}

// ---- shader capture -------------------------------------------------------------------------------------
struct Shader { uint32_t hash; std::vector<uint8_t> code; char kind[3]; };
SRWLOCK g_lock = SRWLOCK_INIT;
std::unordered_map<void*, Shader> g_shaders;
LONG g_nPs = 0, g_nVs = 0, g_nIl = 0, g_nDev = 0;

uint32_t Fnv(const void* p, size_t n) {
    uint32_t h = 2166136261u;
    auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}
void Keep(void* obj, const void* bc, size_t len, const char* kind) {
    Shader s;
    s.hash = Fnv(bc, len);
    s.code.assign(static_cast<const uint8_t*>(bc), static_cast<const uint8_t*>(bc) + len);
    strcpy_s(s.kind, kind);
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    swprintf_s(dir, L"%s\\shaders", g_logDir);
    CreateDirectoryW(dir, nullptr);
    swprintf_s(path, L"%s\\early_%hs_%08X.dxbc", dir, kind, s.hash);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        FILE* f = nullptr;
        if (_wfopen_s(&f, path, L"wb") == 0 && f) { fwrite(bc, 1, len, f); fclose(f); }
    }
    AcquireSRWLockExclusive(&g_lock);
    if (obj) g_shaders[obj] = std::move(s);
    ReleaseSRWLockExclusive(&g_lock);
}

// per-vtable originals (more than one device class is possible; device slots 11..15, context slots 12..21)
struct Hooked { void** vt; void* orig[64]; };
Hooked g_vts[4] = {};
void* Orig(void* obj, int idx) {
    void** vt = *reinterpret_cast<void***>(obj);
    for (auto& h : g_vts) if (h.vt == vt) return h.orig[idx];
    return nullptr;
}
bool Patch(void** vt, int idx, void* hook) {
    if (vt[idx] == hook) return true;
    Hooked* e = nullptr;
    for (auto& h : g_vts) if (h.vt == vt) { e = &h; break; }
    // Each slot is hooked once: someone else (the main DLL) may have chained onto our hook since; patching
    // again would make our "original" point at their hook, which calls back into ours (endless recursion).
    if (e && e->orig[idx]) return true;
    if (!e) for (auto& h : g_vts) if (!h.vt) { e = &h; break; }
    if (!e) return false;
    DWORD old = 0;
    if (!VirtualProtect(&vt[idx], sizeof(void*), PAGE_READWRITE, &old)) return false;
    e->orig[idx] = vt[idx];
    e->vt = vt;
    InterlockedExchangePointer(&vt[idx], hook);
    VirtualProtect(&vt[idx], sizeof(void*), old, &old);
    return true;
}

using CreateIlFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const D3D11_INPUT_ELEMENT_DESC*, UINT, const void*, SIZE_T, ID3D11InputLayout**);
using CreateVsFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11VertexShader**);
using CreatePsFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11PixelShader**);

HRESULT STDMETHODCALLTYPE HkCreateIl(ID3D11Device* d, const D3D11_INPUT_ELEMENT_DESC* e, UINT n, const void* bc, SIZE_T len, ID3D11InputLayout** pp) {
    HRESULT hr = reinterpret_cast<CreateIlFn>(Orig(d, 11))(d, e, n, bc, len, pp);
    if (SUCCEEDED(hr) && pp && *pp && e) {
        // the layout itself as text next to the VS it was made for
        char b[600]; int k = 0;
        for (UINT i = 0; i < n && k < 560; i++)
            k += _snprintf_s(b + k, sizeof(b) - k, _TRUNCATE, " %s%u fmt %d slot %u off %u;", e[i].SemanticName,
                             e[i].SemanticIndex, int(e[i].Format), e[i].InputSlot, e[i].AlignedByteOffset);
        LONG c = InterlockedIncrement(&g_nIl);
        if (c <= 300) Log("input layout %p for VS bytecode %08X:%s", *pp, bc ? Fnv(bc, len) : 0, b);
    }
    return hr;
}
HRESULT STDMETHODCALLTYPE HkCreateVs(ID3D11Device* d, const void* bc, SIZE_T len, ID3D11ClassLinkage* cl, ID3D11VertexShader** pp) {
    HRESULT hr = reinterpret_cast<CreateVsFn>(Orig(d, 12))(d, bc, len, cl, pp);
    if (SUCCEEDED(hr) && pp && *pp && bc) { Keep(*pp, bc, len, "vs"); InterlockedIncrement(&g_nVs); }
    return hr;
}
HRESULT STDMETHODCALLTYPE HkCreatePs(ID3D11Device* d, const void* bc, SIZE_T len, ID3D11ClassLinkage* cl, ID3D11PixelShader** pp) {
    HRESULT hr = reinterpret_cast<CreatePsFn>(Orig(d, 15))(d, bc, len, cl, pp);
    if (SUCCEEDED(hr) && pp && *pp && bc) { Keep(*pp, bc, len, "ps"); InterlockedIncrement(&g_nPs); }
    return hr;
}

// ---- draw stubs (Proton / DXVK only) ---------------------------------------------------------------------
// The main DLL intercepts the four draw calls. On Windows it patches the code of d3d11.dll's draw functions
// (the engine copies their addresses at start-up, before the main DLL loads, so a function-list patch then is
// too late). Under Proton, d3d11.dll is DXVK and that code patch doesn't fit, so here - before the game has
// seen the device - the immediate context's function list gets these stubs for slots 12 / 13 / 20 / 21. They
// call the main DLL's hooks once it registers them (PartyEarly_DrawHooks), the original functions until then.
using DrawIdxFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
using DrawFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
using DrawIdxInstFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
using DrawInstFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
void* volatile g_drawHook[4] = {};      // main DLL: DrawIndexed, Draw, DrawIndexedInstanced, DrawInstanced
void** g_stubVt = nullptr;              // the context vtable the stubs sit in (its originals: Orig)
void STDMETHODCALLTYPE StDrawIdx(ID3D11DeviceContext* c, UINT a, UINT b, INT d) {
    auto h = reinterpret_cast<DrawIdxFn>(g_drawHook[0]);
    (h ? h : reinterpret_cast<DrawIdxFn>(Orig(c, 12)))(c, a, b, d);
}
void STDMETHODCALLTYPE StDraw(ID3D11DeviceContext* c, UINT a, UINT b) {
    auto h = reinterpret_cast<DrawFn>(g_drawHook[1]);
    (h ? h : reinterpret_cast<DrawFn>(Orig(c, 13)))(c, a, b);
}
void STDMETHODCALLTYPE StDrawIdxInst(ID3D11DeviceContext* c, UINT a, UINT b, UINT d, INT e, UINT f) {
    auto h = reinterpret_cast<DrawIdxInstFn>(g_drawHook[2]);
    (h ? h : reinterpret_cast<DrawIdxInstFn>(Orig(c, 20)))(c, a, b, d, e, f);
}
void STDMETHODCALLTYPE StDrawInst(ID3D11DeviceContext* c, UINT a, UINT b, UINT d, UINT e) {
    auto h = reinterpret_cast<DrawInstFn>(g_drawHook[3]);
    (h ? h : reinterpret_cast<DrawInstFn>(Orig(c, 21)))(c, a, b, d, e);
}
bool UnderWine() {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    return nt && GetProcAddress(nt, "wine_get_version") != nullptr;
}

void OnDevice(ID3D11Device* dev, const char* via) {
    if (!dev) return;
    void** vt = *reinterpret_cast<void***>(dev);
    bool ok = Patch(vt, 11, reinterpret_cast<void*>(&HkCreateIl)) && Patch(vt, 12, reinterpret_cast<void*>(&HkCreateVs)) &&
              Patch(vt, 15, reinterpret_cast<void*>(&HkCreatePs));
    LONG n = InterlockedIncrement(&g_nDev);
    Log("device #%ld %p from %s, vtable %p: shader hooks %s", n, dev, via, vt, ok ? "on" : "FAILED");
    if (UnderWine() && !g_stubVt) {
        ID3D11DeviceContext* ctx = nullptr;
        dev->GetImmediateContext(&ctx);
        if (ctx) {
            void** cvt = *reinterpret_cast<void***>(ctx);
            bool d = Patch(cvt, 12, reinterpret_cast<void*>(&StDrawIdx)) && Patch(cvt, 13, reinterpret_cast<void*>(&StDraw)) &&
                     Patch(cvt, 20, reinterpret_cast<void*>(&StDrawIdxInst)) && Patch(cvt, 21, reinterpret_cast<void*>(&StDrawInst));
            if (d) g_stubVt = cvt;
            Log("Proton: draw stubs in the immediate context's vtable %p: %s", cvt, d ? "on" : "FAILED");
            ctx->Release();
        }
    }
}

// ---- d3d11 export patches (jump to hook; the hook restores the bytes around the real call) -------------
struct ExportHook { uint8_t* at; uint8_t orig[14]; uint8_t jmp[14]; };
ExportHook g_cd = {}, g_cdsc = {};
CRITICAL_SECTION g_createCs;
void Write(uint8_t* at, const uint8_t* b) {
    DWORD old = 0;
    VirtualProtect(at, 14, PAGE_EXECUTE_READWRITE, &old);
    memcpy(at, b, 14);
    VirtualProtect(at, 14, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 14);
}
bool Arm(ExportHook& h, void* target, void* hook) {
    if (!target) return false;
    h.at = static_cast<uint8_t*>(target);
    memcpy(h.orig, h.at, 14);
    uint8_t j[14] = {0xFF, 0x25, 0, 0, 0, 0};
    uint64_t to = reinterpret_cast<uint64_t>(hook);
    memcpy(j + 6, &to, 8);
    memcpy(h.jmp, j, 14);
    Write(h.at, h.jmp);
    return true;
}

using CdFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
                              ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
using CdscFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
                                const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

HRESULT WINAPI HkCd(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE sw, UINT f, const D3D_FEATURE_LEVEL* fl, UINT nfl, UINT sdk,
                    ID3D11Device** dev, D3D_FEATURE_LEVEL* ofl, ID3D11DeviceContext** ctx) {
    EnterCriticalSection(&g_createCs);
    Write(g_cd.at, g_cd.orig);
    ID3D11Device* local = nullptr;
    HRESULT hr = reinterpret_cast<CdFn>(g_cd.at)(a, t, sw, f, fl, nfl, sdk, dev ? dev : &local, ofl, ctx);
    Write(g_cd.at, g_cd.jmp);
    LeaveCriticalSection(&g_createCs);
    if (SUCCEEDED(hr)) OnDevice(dev ? *dev : local, "D3D11CreateDevice");
    if (local) local->Release();
    return hr;
}
HRESULT WINAPI HkCdsc(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE sw, UINT f, const D3D_FEATURE_LEVEL* fl, UINT nfl, UINT sdk,
                      const DXGI_SWAP_CHAIN_DESC* sd, IDXGISwapChain** sc, ID3D11Device** dev, D3D_FEATURE_LEVEL* ofl,
                      ID3D11DeviceContext** ctx) {
    EnterCriticalSection(&g_createCs);
    Write(g_cdsc.at, g_cdsc.orig);
    ID3D11Device* local = nullptr;
    HRESULT hr = reinterpret_cast<CdscFn>(g_cdsc.at)(a, t, sw, f, fl, nfl, sdk, sd, sc, dev ? dev : &local, ofl, ctx);
    Write(g_cdsc.at, g_cdsc.jmp);
    LeaveCriticalSection(&g_createCs);
    if (SUCCEEDED(hr)) OnDevice(dev ? *dev : local, "D3D11CreateDeviceAndSwapChain");
    if (local) local->Release();
    return hr;
}

void HookD3D() {
    HMODULE d3d = GetModuleHandleW(L"d3d11.dll");
    if (!d3d) d3d = LoadLibraryW(L"d3d11.dll");
    if (!d3d) { Log("d3d11.dll not available"); return; }
    InitializeCriticalSection(&g_createCs);
    bool a = Arm(g_cd, reinterpret_cast<void*>(GetProcAddress(d3d, "D3D11CreateDevice")), reinterpret_cast<void*>(&HkCd));
    bool b = Arm(g_cdsc, reinterpret_cast<void*>(GetProcAddress(d3d, "D3D11CreateDeviceAndSwapChain")), reinterpret_cast<void*>(&HkCdsc));
    Log("d3d11 device creation hooked (CreateDevice %s, CreateDeviceAndSwapChain %s)", a ? "yes" : "no", b ? "yes" : "no");
}

// ---- the renderer's vertex arena (2026-12-08) ----------------------------------------------------------------
// FUN_140054860 builds the renderer at startup (FUN_1402b22d0), its per-frame vertex arena sized by the immediate of
// `mov dword [rsp+0x20], 0x200000` at 0x140054A0A: 3 rotating 2 MB vertex buffers, minus 0x20000 kept for the
// "Common" pass. A frame past them loses the rest of its draws (the ~1.5 MB frame-data stalls). The main DLL loads
// after the renderer exists, so this thread, started at process start, waits for the unpacked code and patches the
// size before it runs. party.ini [gfx] vertexArenaMB (default 8; 2 = the game's own). The main DLL logs the size
// in effect (simul.cpp, "arena:" lines).
volatile LONG g_arenaMb = 0;   // patched size, for PartyEarly_ArenaMb
bool ProbeArena(const uint8_t* at, const uint8_t* orig, size_t n, bool* built) {
    __try {
        *built = *reinterpret_cast<uintptr_t*>(0x142EBD8F0) != 0;
        return memcmp(at, orig, n) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
DWORD WINAPI ArenaThread(LPVOID) {
    wchar_t ini[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, ini, MAX_PATH);
    if (wchar_t* s = wcsrchr(ini, L'\\')) s[1] = 0;
    wcscat_s(ini, L"party.ini");
    // OFF unless asked for (2026-12-08): patching the code this early trips the game's startup integrity check
    // ("Virus warning: Program integrity check failed", the game closes). Kept only for experiments, under its own
    // key; the arena is grown at run time by the main DLL instead (simul.cpp GrowArena, [gfx] vertexArenaMB).
    const int mb = int(GetPrivateProfileIntW(L"gfx", L"earlyArenaMB", 0, ini));
    if (mb <= 2 || mb > 64) return 0;
    static const uint8_t kOrig[] = {0xC7, 0x44, 0x24, 0x20, 0x00, 0x00, 0x20, 0x00};
    uint8_t* at = reinterpret_cast<uint8_t*>(0x140054A0A);
    const DWORD t0 = GetTickCount();
    unsigned spins = 0;
    while (GetTickCount() - t0 < 120000) {
        bool built = false;
        if (ProbeArena(at, kOrig, sizeof(kOrig), &built)) {
            if (built) { Log("vertex arena: renderer already built, size not changed"); return 0; }
            const uint32_t size = uint32_t(mb) << 20;
            DWORD old;
            if (!VirtualProtect(at, sizeof(kOrig), PAGE_EXECUTE_READWRITE, &old)) { Log("vertex arena: VirtualProtect failed"); return 0; }
            memcpy(at + 4, &size, 4);
            VirtualProtect(at, sizeof(kOrig), old, &old);
            FlushInstructionCache(GetCurrentProcess(), at, sizeof(kOrig));
            InterlockedExchange(&g_arenaMb, mb);
            Log("vertex arena: %d MB (patched %lu ms after load, %u checks)", mb, GetTickCount() - t0, spins);
            return 0;
        }
        if (++spins % 64 == 0) Sleep(0); else YieldProcessor();
    }
    Log("vertex arena: code not found in 2 minutes, size not changed");
    return 0;
}

}  // namespace

// ---- exports ----------------------------------------------------------------------------------------------
extern "C" {
HRESULT WINAPI Proxy_DirectInput8Create(HINSTANCE h, DWORD v, REFIID r, LPVOID* o, LPUNKNOWN u) {
    using Fn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
    auto f = reinterpret_cast<Fn>(Real("DirectInput8Create"));
    return f ? f(h, v, r, o, u) : E_FAIL;
}
HRESULT WINAPI Proxy_DllCanUnloadNow() {
    using Fn = HRESULT(WINAPI*)();
    auto f = reinterpret_cast<Fn>(Real("DllCanUnloadNow"));
    return f ? f() : S_FALSE;
}
HRESULT WINAPI Proxy_DllGetClassObject(REFCLSID c, REFIID r, LPVOID* o) {
    using Fn = HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*);
    auto f = reinterpret_cast<Fn>(Real("DllGetClassObject"));
    return f ? f(c, r, o) : CLASS_E_CLASSNOTAVAILABLE;
}
HRESULT WINAPI Proxy_DllRegisterServer() {
    using Fn = HRESULT(WINAPI*)();
    auto f = reinterpret_cast<Fn>(Real("DllRegisterServer"));
    return f ? f() : E_FAIL;
}
HRESULT WINAPI Proxy_DllUnregisterServer() {
    using Fn = HRESULT(WINAPI*)();
    auto f = reinterpret_cast<Fn>(Real("DllUnregisterServer"));
    return f ? f() : E_FAIL;
}
LPCVOID WINAPI Proxy_GetdfDIJoystick() {
    using Fn = LPCVOID(WINAPI*)();
    auto f = reinterpret_cast<Fn>(Real("GetdfDIJoystick"));
    return f ? f() : nullptr;
}

// For the main DLL (shaderfx.cpp): bytecode of a shader object the game created. 1 = found.
__declspec(dllexport) int PartyEarly_Shader(void* obj, const void** code, size_t* len, uint32_t* hash) {
    int r = 0;
    AcquireSRWLockShared(&g_lock);
    auto it = g_shaders.find(obj);
    if (it != g_shaders.end()) {
        if (code) *code = it->second.code.data();
        if (len) *len = it->second.code.size();
        if (hash) *hash = it->second.hash;
        r = 1;
    }
    ReleaseSRWLockShared(&g_lock);
    return r;
}
// For the main DLL under Proton: its draw hooks (DrawIndexed, Draw, DrawIndexedInstanced, DrawInstanced) go into
// the stubs; origs gets the original functions (for drawing without the hooks). 0 = no stubs (Windows).
__declspec(dllexport) int PartyEarly_DrawHooks(void* const hooks[4], void* origs[4]) {
    if (!g_stubVt) return 0;
    const int slot[4] = {12, 13, 20, 21};
    for (auto& h : g_vts) {
        if (h.vt != g_stubVt) continue;
        for (int k = 0; k < 4; k++) if (origs) origs[k] = h.orig[slot[k]];
    }
    for (int k = 0; k < 4; k++) InterlockedExchangePointer(const_cast<void**>(&g_drawHook[k]), hooks[k]);
    Log("main DLL draw hooks registered in the stubs");
    return 1;
}
__declspec(dllexport) void PartyEarly_Counts(int* devices, int* vs, int* ps) {
    if (devices) *devices = int(g_nDev);
    if (vs) *vs = int(g_nVs);
    if (ps) *ps = int(g_nPs);
}
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&g_logCs);
        InitLogDir(inst);
        Log("==== MvC2 Party early loader (dinput8.dll proxy, pid %lu) ====", GetCurrentProcessId());
        HookD3D();
        if (HANDLE t = CreateThread(nullptr, 0, ArenaThread, nullptr, 0, nullptr)) {
            SetThreadPriority(t, THREAD_PRIORITY_ABOVE_NORMAL);
            CloseHandle(t);
        }
    }
    return TRUE;
}
