#include "shaderfx.h"
#include "gpuab.h"
#include "platdefaults.h"

#include <windows.h>
#include <d3d11.h>
#include <d3dcommon.h>

#include <intrin.h>   // _ReturnAddress (GetData callers)
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <unordered_map>
#include <vector>

#include "gfx.h"
#include "fighter_ps.h"       // g_fighterPs: our direct-colour sprite shader (fxc, build.ps1)
#include "fighter_pal_ps.h"   // g_fighterPalPs: our paletted sprite shader (the fighters)
#include "fighter_boss_ps.h"  // g_fighterBossPs: the same with Boss Clash's armor
#include "rim_vs.h"           // g_rimVs / g_rimPs: the screen-space rim pass (rim_pass.hlsl)
#include "rim_ps.h"
#include "rim_tint_ps.h"     // g_rimTintPs: the fighter tint (rim_pass.hlsl "tint")
#include "normal_h_ps.h"      // g_normalHPs / g_normalLPs: normal-map mode (normal_pass.hlsl)
#include "normal_l_ps.h"
#include "normal_s_ps.h"
#include "atmos.h"
#include "input.h"
#include "stagecfg.h"
#include "stagelight.h"
#include "logdir.h"

namespace shaderfx {
volatile long g_firstDrawWanted = 0;
void (*g_onFirstDraw)(void* ctx) = nullptr;
void (*g_onExec)(void* ctx, bool after) = nullptr;
namespace {

void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char b[2048];
    va_list a;
    va_start(a, fmt);
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, a);
    va_end(a);
    g_log(b);
}

// (2026-12-19: <logs>\shaders, logdir.h - no user folder compiled in)
const wchar_t* ShaderDir() { static const std::wstring d = partylog::Path(L"shaders"); return d.c_str(); }

volatile LONG g_enabled = 1, g_active = 0, g_session = 0;
volatile LONG g_installed = 0;

// ---- shader bytecode capture ----------------------------------------------------------------------------
SRWLOCK g_shLock = SRWLOCK_INIT;
std::unordered_map<void*, uint32_t> g_shHash;   // shader object -> FNV-1a of its bytecode
LONG g_nPs = 0, g_nVs = 0;

uint32_t Fnv(const void* p, size_t n) {
    uint32_t h = 2166136261u;
    auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}
void Remember(void* obj, const void* bc, size_t len, const char* kind) {
    uint32_t h = Fnv(bc, len);
    AcquireSRWLockExclusive(&g_shLock);
    g_shHash[obj] = h;
    ReleaseSRWLockExclusive(&g_shLock);
    CreateDirectoryW(ShaderDir(), nullptr);
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%s\\%hs_%08X.dxbc", ShaderDir(), kind, h);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        FILE* f = nullptr;
        if (_wfopen_s(&f, path, L"wb") == 0 && f) { fwrite(bc, 1, len, f); fclose(f); }
    }
}
// The early loader (src\early, dinput8.dll) captured the game's shaders at creation.
using EarlyShaderFn = int (*)(void*, const void**, size_t*, uint32_t*);
EarlyShaderFn EarlyFn() {
    static EarlyShaderFn fn = nullptr;
    static bool looked = false;
    if (!looked) {
        HMODULE m = GetModuleHandleW(L"dinput8.dll");
        if (m) fn = reinterpret_cast<EarlyShaderFn>(GetProcAddress(m, "PartyEarly_Shader"));
        looked = m != nullptr;   // look again later if dinput8 isn't loaded yet
    }
    return fn;
}
bool EarlyLoaded() { return EarlyFn() != nullptr; }
// Bytecode of a game shader object (early loader), or false.
bool EarlyCode(void* obj, const void** code, size_t* len, uint32_t* hash) {
    EarlyShaderFn f = EarlyFn();
    return f && obj && f(obj, code, len, hash) == 1;
}

uint32_t HashOf(void* obj) {
    if (!obj) return 0;
    uint32_t eh = 0;
    if (EarlyCode(obj, nullptr, nullptr, &eh)) return eh;
    AcquireSRWLockShared(&g_shLock);
    auto it = g_shHash.find(obj);
    uint32_t h = it == g_shHash.end() ? 0 : it->second;
    ReleaseSRWLockShared(&g_shLock);
    return h;
}

// ---- fighter tile views (game thread writes, render thread reads) -------------------------------------
SRWLOCK g_tileLock = SRWLOCK_INIT;
std::vector<uintptr_t> g_tiles;   // sorted raw pointers held by engine textures 0x10..0x3FF (+0x48 / +0x80)
bool IsFighterView(void* v) {
    if (!v) return false;
    AcquireSRWLockShared(&g_tileLock);
    bool r = std::binary_search(g_tiles.begin(), g_tiles.end(), reinterpret_cast<uintptr_t>(v));
    ReleaseSRWLockShared(&g_tileLock);
    return r;
}

// ---- bound state per context ----------------------------------------------------------------------------
struct CtxState { void* ctx; void* ps; void* vs; void* srv[2]; };
CtxState g_ctx[8] = {};
CtxState& StateOf(void* ctx) {
    for (auto& c : g_ctx) if (c.ctx == ctx) return c;
    for (auto& c : g_ctx) if (!c.ctx) { c.ctx = ctx; return c; }
    return g_ctx[7];
}

// ---- trace ---------------------------------------------------------------------------------------------
volatile LONG g_traceReq = 0, g_tracing = 0;
int g_traceN = 0, g_traceFighter = 0;

// ---- hooks ---------------------------------------------------------------------------------------------
using CreatePsFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11PixelShader**);
using CreateVsFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11VertexShader**);
using SetSrvFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, ID3D11ShaderResourceView* const*);
using SetPsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11PixelShader*, ID3D11ClassInstance* const*, UINT);
using SetVsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11VertexShader*, ID3D11ClassInstance* const*, UINT);
using DrawIdxFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
using DrawFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
// Originals per hooked vtable (the dummy device's class and the game's may differ; each call goes back to
// the function of its own object's vtable).
struct Hooked { void** vt; void* orig[64]; void* hook[64]; };
Hooked g_vts[6] = {};
template <typename F> F Orig(void* obj, int idx) {
    void** vt = *reinterpret_cast<void***>(obj);
    for (auto& h : g_vts) if (h.vt == vt) return reinterpret_cast<F>(h.orig[idx]);
    return nullptr;
}
#define o_CreatePs Orig<CreatePsFn>(d, 15)
#define o_CreateVs Orig<CreateVsFn>(d, 12)
#define o_SetSrv Orig<SetSrvFn>(c, 8)
#define o_SetPs Orig<SetPsFn>(c, 9)
#define o_SetVs Orig<SetVsFn>(c, 11)
#define o_DrawIdx Orig<DrawIdxFn>(c, 12)
#define o_Draw Orig<DrawFn>(c, 13)

HRESULT STDMETHODCALLTYPE HkCreatePs(ID3D11Device* d, const void* bc, SIZE_T len, ID3D11ClassLinkage* cl, ID3D11PixelShader** pp) {
    HRESULT hr = o_CreatePs(d, bc, len, cl, pp);
    if (SUCCEEDED(hr) && pp && *pp && bc) {
        __try { Remember(*pp, bc, len, "ps"); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        InterlockedIncrement(&g_nPs);
    }
    return hr;
}
HRESULT STDMETHODCALLTYPE HkCreateVs(ID3D11Device* d, const void* bc, SIZE_T len, ID3D11ClassLinkage* cl, ID3D11VertexShader** pp) {
    HRESULT hr = o_CreateVs(d, bc, len, cl, pp);
    if (SUCCEEDED(hr) && pp && *pp && bc) {
        __try { Remember(*pp, bc, len, "vs"); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        InterlockedIncrement(&g_nVs);
    }
    return hr;
}
void STDMETHODCALLTYPE HkSetSrv(ID3D11DeviceContext* c, UINT start, UINT n, ID3D11ShaderResourceView* const* v) {
    CtxState& s = StateOf(c);
    for (UINT i = 0; i < n; i++) {
        UINT slot = start + i;
        if (slot < 2) s.srv[slot] = v ? v[i] : nullptr;
    }
    o_SetSrv(c, start, n, v);
}
LONG g_traceSetPs = 0;
// Per-frame counters (Deck speed work 2026-12-19): our own shader / render-target changes and the draws, logged ~10 s
LONG g_cPsSet = 0, g_cRtSet = 0, g_cDrawOurs = 0, g_cDrawOther = 0;
bool FxOn();
ID3D11PixelShader* ReplacementFor(void* ps);
// (2026-12-19 Deck: binding ours where the game sets its sprite shader instead of around each draw was tried - no
// faster, ~1400 shader changes a frame either way since the sprite draws alternate with others - and the fighters lost
// their light (the rim pass's own shader sets moved the tracked game shader). Back to the per-draw swap.)
bool FxLazy() { return false; }
void STDMETHODCALLTYPE HkSetPs(ID3D11DeviceContext* c, ID3D11PixelShader* ps, ID3D11ClassInstance* const* ci, UINT n) {
    StateOf(c).ps = ps;
    if (g_tracing) g_traceSetPs++;
    o_SetPs(c, ps, ci, n);
}
void STDMETHODCALLTYPE HkSetVs(ID3D11DeviceContext* c, ID3D11VertexShader* vs, ID3D11ClassInstance* const* ci, UINT n) {
    StateOf(c).vs = vs;
    o_SetVs(c, vs, ci, n);
}
void TraceDraw(ID3D11DeviceContext* c, const char* kind, UINT count) {
    if (g_firstDrawWanted && g_onFirstDraw && InterlockedExchange(&g_firstDrawWanted, 0)) g_onFirstDraw(c);
    if (!g_tracing || g_traceN >= 4000) return;
    CtxState& s = StateOf(c);
    bool f = IsFighterView(s.srv[0]);
    if (f) g_traceFighter++;
    ID3D11RenderTargetView* trt[2] = {};
    c->OMGetRenderTargets(2, trt, nullptr);
    ID3D11BlendState* tbs = nullptr; float tbf[4]; UINT tbm = 0; c->OMGetBlendState(&tbs, tbf, &tbm);
    D3D11_BLEND_DESC tbd{}; if (tbs) tbs->GetDesc(&tbd);
    Logf("shaderfx trace #%d ctx %p %s %u: vs %p ps %p (%08X) srv0 %p srv1 %p rt0 %p rt1 %p blend %d/%d/%d wm %X%s", g_traceN, c, kind, count, s.vs, s.ps,
         HashOf(s.ps), s.srv[0], s.srv[1], trt[0], trt[1], tbd.RenderTarget[0].BlendEnable, tbd.RenderTarget[0].SrcBlend,
         tbd.RenderTarget[0].DestBlend, tbd.RenderTarget[0].RenderTargetWriteMask, f ? " FIGHTER" : "");
    for (auto* r : trt) if (r) r->Release();
    if (tbs) tbs->Release();
    g_traceN++;
}
// ---- our sprite shader --------------------------------------------------------------------------------
// MvC2's sprite PS (captured by the early loader) has bytecode hash kSpritePs; our replacement (fighter_ps.hlsl)
// takes its place for every draw that uses it, plus our constant buffer in slot b5.
constexpr uint32_t kSpritePs = 0xE5BE275E;      // direct-colour sprites
constexpr uint32_t kSpritePalPs = 0x4AE8D037;   // paletted sprites (the fighters)
volatile LONG g_frameNo = 0;   // counted at Present
ID3D11PixelShader* g_ourPs = nullptr;
ID3D11PixelShader* g_ourPalPs = nullptr;
ID3D11PixelShader* g_ourBossPs = nullptr;   // g_ourPalPs + the armor: only while it shows (much heavier, 2026-12-31)
volatile ULONGLONG g_bossGlassUntil = 0;    // SetBossGlass
ID3D11Buffer* g_cb = nullptr;
// effect-colour rows of mixed tiles (SetFxRows -> fighter_ps.hlsl cbuffer PartyFx, slot b6): 32 x uint (low 16 bits)
ID3D11Buffer* g_fxCb = nullptr;
SRWLOCK g_fxLock = SRWLOCK_INIT;
uint32_t g_fxRowsNow[32] = {};
float g_bossNow[11] = {};      // SetBossGlass; behind the rows in the same buffer (feet px, texel px, armor, crack, grow, flash, armor colour; the time is added)
volatile LONG g_fxVer = 0;
LONG g_fxVerUp = -1;
volatile LONG g_debug = 0;
std::unordered_map<void*, ID3D11PixelShader*> g_repl;   // game PS -> ours (nullptr = leave); render thread only
LONG g_swapped = 0;
struct LightCb { float col[4]; float params[4]; };

bool IsOurSprite(void* ps) { return ps && (ps == g_ourPs || ps == g_ourPalPs || ps == g_ourBossPs); }
bool FxOn() { return g_enabled && g_active && g_ourPs && g_ourPalPs && !gpuab::Off(gpuab::kNoFighterFx); }
ID3D11PixelShader* ReplacementFor(void* ps) {
    if (!ps) return nullptr;
    auto it = g_repl.find(ps);
    if (it != g_repl.end()) return it->second;
    uint32_t h = 0;
    ID3D11PixelShader* r = nullptr;
    if (EarlyCode(ps, nullptr, nullptr, &h)) r = h == kSpritePs ? g_ourPs : h == kSpritePalPs ? g_ourPalPs : nullptr;
    if (r) Logf("shaderfx: MvC2 sprite shader %08X is %p -> ours", h, ps);
    g_repl[ps] = r;
    return r;
}

// trampolines of the inline-hooked draw calls (set in HookDraws): call these to draw without our hooks
using DrawIdxInstFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
using DrawInstFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
using ExecFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11CommandList*, BOOL);
DrawIdxFn t_DrawIdx = nullptr;
DrawFn t_Draw = nullptr;
DrawIdxInstFn t_DrawIdxInst = nullptr;
DrawInstFn t_DrawInst = nullptr;

// ---- screen-space rim pass (rim_pass.hlsl) --------------------------------------------------------------
// During sprite draws a screen-sized mask texture is bound as render target 1 (our sprite shaders write the
// fighter mask there). When the game moves on to another render target (or the frame ends), one full-screen
// pass adds the lava light along the fighters' lower edges onto the target they were drawn to.
ID3D11VertexShader* g_rimVsObj = nullptr;
ID3D11PixelShader* g_rimPsObj = nullptr;
ID3D11BlendState* g_rimBlend = nullptr;
ID3D11PixelShader* g_tintPsObj = nullptr;   // fighter tint (custom stages: SetFighterTint)
ID3D11BlendState* g_tintBlend = nullptr;    // src x dest + dest x src = 2 x src x dest
ID3D11RasterizerState* g_rimRs = nullptr;
ID3D11DepthStencilState* g_rimDs = nullptr;
ID3D11Texture2D* g_mask = nullptr;
ID3D11RenderTargetView* g_maskRtv = nullptr;
ID3D11ShaderResourceView* g_maskSrv = nullptr;
UINT g_maskW = 0, g_maskH = 0;
ID3D11RenderTargetView* g_maskTarget = nullptr;   // the game target the mask belongs to (AddRef'd while pending)
LONG g_maskFrame = -1;
bool g_maskPending = false;
LONG g_rimPasses = 0;
ID3D11DeviceContext* g_immCtx = nullptr;   // the game's immediate context (HookGameDevice): queries are tracked there only
void MakeRimRes(ID3D11Device* dev) {
    if (g_rimBlend) return;
    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = TRUE;   // dest * (1 + src): brightens in proportion to the colour there
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_COLOR;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev->CreateBlendState(&bd, &g_rimBlend);
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_COLOR;   // tint: 2 x src x dest (src = half the multiplier)
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_SRC_COLOR;
    dev->CreateBlendState(&bd, &g_tintBlend);
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    dev->CreateRasterizerState(&rd, &g_rimRs);
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = FALSE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dev->CreateDepthStencilState(&dd, &g_rimDs);
}

// The mask for a game target of this size (recreated when the size changes).
bool EnsureMask(ID3D11RenderTargetView* rt) {
    ID3D11Resource* res = nullptr;
    rt->GetResource(&res);
    if (!res) return false;
    ID3D11Texture2D* tex = nullptr;
    res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex));
    res->Release();
    if (!tex) return false;
    D3D11_TEXTURE2D_DESC td;
    tex->GetDesc(&td);
    tex->Release();
    if (g_mask && td.Width == g_maskW && td.Height == g_maskH) return true;
    if (g_maskSrv) { g_maskSrv->Release(); g_maskSrv = nullptr; }
    if (g_maskRtv) { g_maskRtv->Release(); g_maskRtv = nullptr; }
    if (g_mask) { g_mask->Release(); g_mask = nullptr; }
    ID3D11Device* dev = nullptr;
    rt->GetDevice(&dev);
    if (!dev) return false;
    D3D11_TEXTURE2D_DESC md{};
    md.Width = td.Width;
    md.Height = td.Height;
    md.MipLevels = 1;
    md.ArraySize = 1;
    md.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    md.SampleDesc = td.SampleDesc;   // MRT: same sample count as target 0
    md.Usage = D3D11_USAGE_DEFAULT;
    md.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    bool ok = SUCCEEDED(dev->CreateTexture2D(&md, nullptr, &g_mask)) &&
              SUCCEEDED(dev->CreateRenderTargetView(g_mask, nullptr, &g_maskRtv)) &&
              SUCCEEDED(dev->CreateShaderResourceView(g_mask, nullptr, &g_maskSrv));
    MakeRimRes(dev);
    dev->Release();
    if (!ok) { Logf("shaderfx: fighter mask %ux%u could not be created", td.Width, td.Height); return false; }
    g_maskW = td.Width;
    g_maskH = td.Height;
    Logf("shaderfx: fighter mask %ux%u (samples %u)", td.Width, td.Height, td.SampleDesc.Count);
    return true;
}

// ---- normal-map mode (normal_pass.hlsl): a copy of the target (the fighters' colours) + a height target ----
ID3D11PixelShader* g_nHeightPs = nullptr;
ID3D11PixelShader* g_nLightPs = nullptr;
ID3D11PixelShader* g_nSnowPs = nullptr;      // glacier snow over the lit fighters (alpha blend)
ID3D11BlendState* g_alphaBlend = nullptr;    // src alpha / inverse src alpha, colour only
ID3D11Texture2D* g_scene = nullptr;
ID3D11ShaderResourceView* g_sceneSrv = nullptr;
ID3D11Texture2D* g_height = nullptr;
ID3D11RenderTargetView* g_heightRtv = nullptr;
ID3D11ShaderResourceView* g_heightSrv = nullptr;
D3D11_TEXTURE2D_DESC g_sceneDesc = {};
ID3D11BlendState* g_noBlend = nullptr;
volatile LONG g_lightMode = 2;   // 0 rim glow, 1 normal maps, 2 both (default)

DXGI_FORMAT ViewFormat(DXGI_FORMAT f) {   // typeless targets need a typed format to be read
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default: return f;
    }
}
// Resources for a target texture of this description (recreated when it changes). The target texture is returned
// AddRef'd in *tex (for the copy).
bool EnsureNormalRes(ID3D11RenderTargetView* rt, ID3D11Texture2D** tex) {
    *tex = nullptr;
    ID3D11Resource* res = nullptr;
    rt->GetResource(&res);
    if (!res) return false;
    res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(tex));
    res->Release();
    if (!*tex) return false;
    D3D11_TEXTURE2D_DESC td;
    (*tex)->GetDesc(&td);
    if (td.SampleDesc.Count != 1) return false;   // (the game's target is single-sampled)
    if (g_scene && td.Width == g_sceneDesc.Width && td.Height == g_sceneDesc.Height && td.Format == g_sceneDesc.Format) return true;
    auto rel = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
    rel(g_sceneSrv); rel(g_scene); rel(g_heightSrv); rel(g_heightRtv); rel(g_height);
    ID3D11Device* dev = nullptr;
    rt->GetDevice(&dev);
    if (!dev) return false;
    D3D11_TEXTURE2D_DESC sd = td;
    sd.Usage = D3D11_USAGE_DEFAULT;
    sd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    sd.CPUAccessFlags = 0;
    sd.MiscFlags = 0;
    sd.MipLevels = 1;
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
    vd.Format = ViewFormat(td.Format);
    vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    vd.Texture2D.MipLevels = 1;
    D3D11_TEXTURE2D_DESC hd{};
    hd.Width = td.Width;
    hd.Height = td.Height;
    hd.MipLevels = 1;
    hd.ArraySize = 1;
    hd.Format = DXGI_FORMAT_R16_FLOAT;
    hd.SampleDesc.Count = 1;
    hd.Usage = D3D11_USAGE_DEFAULT;
    hd.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    bool ok = td.MipLevels == 1 && td.ArraySize == 1 && SUCCEEDED(dev->CreateTexture2D(&sd, nullptr, &g_scene)) &&
              SUCCEEDED(dev->CreateShaderResourceView(g_scene, &vd, &g_sceneSrv)) &&
              SUCCEEDED(dev->CreateTexture2D(&hd, nullptr, &g_height)) &&
              SUCCEEDED(dev->CreateRenderTargetView(g_height, nullptr, &g_heightRtv)) &&
              SUCCEEDED(dev->CreateShaderResourceView(g_height, nullptr, &g_heightSrv));
    if (!g_noBlend) {
        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].BlendEnable = FALSE;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        dev->CreateBlendState(&bd, &g_noBlend);
    }
    if (!g_alphaBlend) {
        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        dev->CreateBlendState(&bd, &g_alphaBlend);
    }
    dev->Release();
    if (!ok) {
        Logf("shaderfx: normal-map targets could not be created (target %ux%u format %d, mips %u)", td.Width, td.Height,
             int(td.Format), td.MipLevels);
        rel(g_sceneSrv); rel(g_scene); rel(g_heightSrv); rel(g_heightRtv); rel(g_height);
        (*tex)->Release();
        *tex = nullptr;
        return false;
    }
    g_sceneDesc = td;
    Logf("shaderfx: normal-map targets %ux%u (scene format %d)", td.Width, td.Height, int(td.Format));
    return true;
}

D3D11_VIEWPORT g_gameVp = {};   // the game's sprite viewport (taken at the frame's first sprite draw)

// Lighting constants, shared by every lighting shader (layout + meaning: rim_pass.hlsl).
struct LightCbFull {
    float common[4];    // time, debug view, sprite texel px, number of lights
    float normal[4];    // bevel, roundness, detail, inner-edge weight
    float extra[4];     // smoothing texels, clip row, ambient level, rim width px
    float ambient[4];   // ambient colour
    float la[8][4];     // key: dir xy, -, depth | point: target px xy, radius px, depth
    float lb[8][4];     // colour x intensity x animation, type
    float lc[8][4];     // floor: x0 px, x1 px, shimmer, shimmer speed
    float style[4];     // x = side-glow step px per k (rim glow style: bold 0.3 x rim width, classic 1),
                        // yz = the stage origin in target px (water patterns are anchored to it)
    float snow[4];      // x = snow on upward-facing parts, 0..1 (normal_pass.hlsl; glacier), y = fighters in snowF
    float snowF[6][4];  // per fighter: screen x (target px), snow amount 0..1
    float tint[4];      // fighter tint: rgb, amount (rim_pass.hlsl "tint")
    float tint2[4];     // x = glow
};
static_assert(sizeof(LightCbFull) % 16 == 0, "constant buffer size");

// The animation of a light at time t (1 = full).
float AnimFactor(const stagelight::Light& l, float t) {
    float s = l.speed, ph = l.phase;
    switch (l.anim) {
    case stagelight::kPulse: return 0.75f + 0.25f * sinf(t * 3.f * s + ph);
    case stagelight::kFlicker:
        return 0.8f + 0.2f * (0.5f + 0.5f * (0.55f * sinf(t * 6.3f * s + ph) + 0.3f * sinf(t * 11.7f * s + 1.3f + ph) +
                                             0.15f * sinf(t * 23.1f * s + 0.4f + ph)));
    case stagelight::kBlink: return sinf(t * 3.f * s + ph) > 0.f ? 1.f : 0.15f;
    default: return 1.f;
    }
}

// What the lighting pass needs to know about the match it lights (the last rewritten frame's). Two monitors
// (2026-12-25, TheSplitScreenGuy: no cave water on the fighters of the second monitor): several matches a frame go
// through the same target, and by the time the render thread gets to one the draw thread is at another - so each
// match's view is kept right after it was drawn (KeepLightView), by its marker number; the main screen's match has kMainView.
struct LightView {
    int stage = -1;
    bool cam = false, cam2d = false;
    float m[32] = {}, cx = 0.f, cy = 0.f, zm = 1.f;
    atmos::MoveLightOut ml[4] = {};
    int nml = 0;
    float snowX[6] = {}, snowAmt[6] = {};
    int nSnow = 0;
};
constexpr int kViews = 4, kMainView = 3;
LightView g_views[kViews];
SRWLOCK g_viewLock = SRWLOCK_INIT;
int g_viewUse = -1;            // render thread: the kept view of the match being lit (-1 = the live one)
LONG g_markerFrame = -100;     // render thread: the frame the last marker came in
LightView LiveView() {
    LightView v;
    v.stage = stagelight::FrameStage();
    v.cam = stagelight::Camera(v.m);
    v.cam2d = atmos::DrawCamera(&v.cx, &v.cy, &v.zm);
    v.nml = atmos::MoveLights(v.ml, 4);
    if (v.stage == 0x07) v.nSnow = atmos::FighterSnow(v.snowX, v.snowAmt, 6);
    return v;
}
LightView ViewNow() {
    const int k = g_viewUse >= 0 ? g_viewUse : g_frameNo == g_markerFrame ? kMainView : -1;
    if (k < 0) return LiveView();
    AcquireSRWLockShared(&g_viewLock);
    LightView v = g_views[k];
    ReleaseSRWLockShared(&g_viewLock);
    return v;
}

// The current stage's lights into the constants: animations, positions projected through the frame's stage camera
// into target pixels (the game's sprite viewport), strength x the editor's "Light strength" slider.
void FillLights(LightCbFull& cb, float t, float pct, float texel, const LightView& view) {
    const int stage = view.stage;
    auto project = [&](float x, float y, float z, float* nx, float* ny) {
        return view.cam && stagelight::ProjectWith(view.m, x, y, z, nx, ny);
    };
    cb.extra[2] = 0.7f;   // ambient level / colour when the stage has none
    cb.ambient[0] = cb.ambient[1] = cb.ambient[2] = 1.f;
    cb.common[3] = 0.f;
    if (stage < 0 || g_gameVp.Width <= 0.f) {
        static ULONGLONG lastNo = 0;
        if (GetTickCount64() - lastNo > 10000) {
            lastNo = GetTickCount64();
            Logf("shaderfx: no stage lights this frame (stage %d, viewport width %.0f)", stage, g_gameVp.Width);
        }
        return;
    }
    const D3D11_VIEWPORT& vp = g_gameVp;
    auto toPx = [&](float nx, float ny, float* px, float* py) {
        *px = vp.TopLeftX + (nx * 0.5f + 0.5f) * vp.Width;
        *py = vp.TopLeftY + (0.5f - ny * 0.5f) * vp.Height;
    };
    {   // the stage's origin on screen: water patterns (shimmer, reflections) are drawn relative to it, so they stay
        // put on a fighter standing still while the camera moves (TheSplitScreenGuy 2026-11-25)
        // 2026-12-06 (TheSplitScreenGuy: cave water "goes crazy when the camera moves"): from the game's 2D camera, which the
        // fighters are placed with (the 3D stage origin is off their plane, so it slid at another rate). The screen
        // shows 640 x 480 world units x zoom; the camera height moves the picture by the same scale (party.cpp
        // GroundShift: 2/480 NDC per unit). Any fixed offset is fine: only the movement matters.
        const float cx = view.cx, cy = view.cy, zm = view.zm;
        float nx, ny, px, py;
        if (view.cam2d && zm > 0.f) {
            cb.style[1] = vp.TopLeftX + 0.5f * vp.Width - cx * vp.Width / (640.f * zm);
            cb.style[2] = vp.TopLeftY + 0.5f * vp.Height - (cy - 95.f) * vp.Height / (480.f * zm);
        } else if (project(0.f, 0.f, 0.f, &nx, &ny)) {
            toPx(nx, ny, &px, &py);
            cb.style[1] = px; cb.style[2] = py;
        }
    }
    // Airship weather (atmos::AirshipClear, from its sky tint): the stage's lights are the cloudy look; in clear
    // sky the key lights get stronger and warmer (sunlight) and the ambient bluer / a little brighter
    const float clear = stage == 0x00 ? atmos::AirshipClear() : 0.f;
    // glacier under the ice arch: the sky's light (the aurora behind, the snow's bounce) cut by up to half
    const float shelter = stage == 0x07 ? 1.f - 0.5f * atmos::ArchCover() : 1.f;
    // special-move lights (atmos: bright effect sprites) take the last slots
    const atmos::MoveLightOut* ml = view.ml;
    const int nml = view.nml;
    const int maxStage = stagelight::kMaxLights - nml;
    int n = 0;
    for (stagelight::Light l : stagelight::Get(stage)) {
        float a = AnimFactor(l, t);
        if (clear > 0.f && l.type == stagelight::kKey) {
            l.intensity *= 1.f + 0.7f * clear;
            l.r += (1.f - l.r) * clear; l.g += (0.95f - l.g) * clear; l.b += (0.85f - l.b) * clear;
        }
        if (l.type == stagelight::kAmbient) {
            cb.extra[2] = l.intensity + 0.1f * clear;
            cb.ambient[0] = l.r + (0.8f - l.r) * clear; cb.ambient[1] = l.g + (0.88f - l.g) * clear;
            cb.ambient[2] = l.b + (1.f - l.b) * clear;
            continue;
        }
        if (n >= maxStage) break;
        float x = l.x +(l.anim == stagelight::kSweep ? l.swing * sinf(t * l.speed + l.phase) : 0.f);
        float k = l.intensity * a * pct * shelter;
        if (l.type == stagelight::kPoint) {
            float nx, ny, rx, ry;
            if (!project(x, l.y, 0.f, &nx, &ny) || !project(x + l.radius, l.y, 0.f, &rx, &ry)) continue;
            float px, py, qx, qy;
            toPx(nx, ny, &px, &py);
            toPx(rx, ry, &qx, &qy);
            cb.la[n][0] = px; cb.la[n][1] = py; cb.la[n][2] = fabsf(qx - px); cb.la[n][3] = l.depth;
        } else if (l.type == stagelight::kFloor) {
            float ax, ay, bx, by, px0, py0, px1, py1;
            if (!project(l.x0, 0.f, 0.f, &ax, &ay) || !project(l.x1, 0.f, 0.f, &bx, &by)) continue;
            toPx(ax, ay, &px0, &py0);
            toPx(bx, by, &px1, &py1);
            cb.lc[n][0] = px0 < px1 ? px0 : px1; cb.lc[n][1] = px0 < px1 ? px1 : px0;
            // shimmer: 1; + water reflections over the whole fighter (caustics) on stages with real water
            // (2026-11-25, TheSplitScreenGuy: cave "as if the pool water was reflecting on them")
            cb.lc[n][2] = l.anim == stagelight::kShimmer ? 1.f + stagecfg::Reflect(stage) / 100.f : 0.f;
            cb.lc[n][3] = l.speed;
        } else {   // key
            cb.la[n][0] = x; cb.la[n][1] = l.y; cb.la[n][2] = 0.f; cb.la[n][3] = l.depth;
        }
        cb.lb[n][0] = l.r * k; cb.lb[n][1] = l.g * k; cb.lb[n][2] = l.b * k; cb.lb[n][3] = float(l.type);
        n++;
    }
    for (int i = 0; i < nml && n < stagelight::kMaxLights; i++) {
        float px, py;
        toPx(ml[i].x, ml[i].y, &px, &py);
        cb.la[n][0] = px; cb.la[n][1] = py; cb.la[n][2] = ml[i].radius * 0.5f * vp.Width * 1.6f; cb.la[n][3] = 0.f;
        cb.lb[n][0] = ml[i].r * 1.4f; cb.lb[n][1] = ml[i].g * 1.4f; cb.lb[n][2] = ml[i].b * 1.4f;
        cb.lb[n][3] = float(stagelight::kPoint);
        n++;
    }
    cb.common[3] = float(n);
    static ULONGLONG lastLog = 0;
    if (GetTickCount64() - lastLog > 10000) {
        lastLog = GetTickCount64();
        Logf("shaderfx: stage %02X: %d lights, first at %.0f,%.0f px (radius %.0f px, colour x %.2f), viewport %.0f,%.0f %.0fx%.0f, texel %.2f",
             stage & 0xFF, n, n ? cb.la[0][0] : 0.f, n ? cb.la[0][1] : 0.f, n ? cb.la[0][2] : 0.f, n ? cb.lb[0][0] : 0.f,
             vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, texel);
    }
}
volatile LONG g_normalSmooth = 80;   // 0..100 % -> normals measured over 1..4 sprite texels
volatile LONG g_rimStyle = 1;        // rim glow: 1 bold (wider side glow, brighter lava), 0 classic
volatile float g_spriteZoom = 1.f;   // Hero Clash zoom-out (sprites 1/zoom as big)
volatile LONG g_spriteZoomFrame = -100;   // frame it was last set (stale after a couple of frames = no zoom)
// Hero Clash panel: the lighting leaves everything below its top edge alone (NDC of the game's picture; set by
// the panel every frame it is drawn, stale after 200 ms). Converted to target pixels with the viewport the
// game draws its sprites with (taken at the frame's first sprite draw).
volatile float g_clipNdc = -2.f;
volatile ULONGLONG g_clipTick = 0;

// The lighting pass onto g_maskTarget (rim glow or normal maps); every piece of state it touches is put back.
// Fighter tint (customstage, draw thread; read here on the render thread - a torn read for a frame is harmless)
volatile float g_tint[5] = {1.f, 1.f, 1.f, 0.f, 0.f};   // r, g, b, amount, glow
volatile ULONGLONG g_tintTick = 0;

void RimPass(ID3D11DeviceContext* c) {
    g_maskPending = false;
    ID3D11RenderTargetView* target = g_maskTarget;
    g_maskTarget = nullptr;
    if (!target) return;
    if (g_tracing) Logf("shaderfx trace: RIM PASS on target %p (after draw #%d)", target, g_traceN);
    if (gpuab::Off(gpuab::kNoRim) || gpuab::Off(gpuab::kNoMask)) { target->Release(); return; }   // (passAB steps)
    if (g_rimVsObj && g_rimPsObj && g_rimBlend && g_maskSrv && t_Draw) {
        ID3D11RenderTargetView* oRtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
        ID3D11DepthStencilView* oDsv = nullptr;
        c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, oRtv, &oDsv);
        UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        D3D11_VIEWPORT oVp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
        c->RSGetViewports(&nvp, oVp);
        ID3D11RasterizerState* oRs = nullptr; c->RSGetState(&oRs);
        ID3D11BlendState* oBs = nullptr; float oBf[4]; UINT oMask = 0; c->OMGetBlendState(&oBs, oBf, &oMask);
        ID3D11DepthStencilState* oDs = nullptr; UINT oRef = 0; c->OMGetDepthStencilState(&oDs, &oRef);
        ID3D11InputLayout* oIl = nullptr; c->IAGetInputLayout(&oIl);
        D3D11_PRIMITIVE_TOPOLOGY oTop; c->IAGetPrimitiveTopology(&oTop);
        ID3D11VertexShader* oVs = nullptr; c->VSGetShader(&oVs, nullptr, nullptr);
        ID3D11PixelShader* oPs = nullptr; c->PSGetShader(&oPs, nullptr, nullptr);
        ID3D11GeometryShader* oGs = nullptr; c->GSGetShader(&oGs, nullptr, nullptr);
        ID3D11ShaderResourceView* oSrv[3] = {}; c->PSGetShaderResources(0, 3, oSrv);
        ID3D11Buffer* oCb = nullptr; c->PSGetConstantBuffers(5, 1, &oCb);

        // constants. A sprite texel is ~height/256 px of the target (the game's 480-line picture, 2x).
        // the stage's overrides or the global settings (stagecfg, editor Game settings)
        const LightView view = ViewNow();
        const int fstage = view.stage;
        const int lightMode = stagecfg::FighterLight(fstage);
        float pct = stagecfg::Light(fstage) ? stagecfg::LightStrength(fstage) / 100.f : 0.f;
        float zoom = g_frameNo - g_spriteZoomFrame <= 2 ? g_spriteZoom : 1.f;
        float texel = g_maskH / 256.f / (zoom > 1.f ? zoom : 1.f);   // Hero Clash: sprites drawn smaller
        bool normal = lightMode >= 1 && g_nHeightPs && g_nLightPs;   // 1 normal maps, 2 + rim glow
        LightCbFull cb = {};
        const float tNow = float(GetTickCount64() % 3600000ull) / 1000.f;
        cb.common[0] = tNow;
        cb.common[1] = float(g_debug);
        cb.common[2] = texel;
        cb.normal[0] = 7.f; cb.normal[1] = 1.f; cb.normal[2] = 0.6f; cb.normal[3] = 0.7f;   // the editor preview's recipe
        cb.extra[0] = 1.f + 3.f * stagecfg::NormalSmooth(fstage) / 100.f;   // smoothing texels
        cb.extra[3] = 4.f * texel;                         // rim width
        cb.style[0] = stagecfg::RimStyle(fstage) ? (cb.extra[3] > 1.f ? cb.extra[3] : 1.f) * 0.3f : 1.f;   // side-glow step
        FillLights(cb, tNow, pct, texel, view);                  // the stage's lights (+ ambient level / colour)
        {   // facing-aware sun light (rim_pass / normal_pass): party.ini [gfx] sunFacing = 0..200 %, default 100
            static ULONGLONG readAt = 0; static int sunPct = 100; const ULONGLONG nowT = GetTickCount64();
            if (nowT - readAt > 2000 && !input::IniPath().empty()) { readAt = nowT; sunPct = int(GetPrivateProfileIntW(L"gfx", L"sunFacing", 100, input::IniPath().c_str())); }
            cb.style[3] = float(sunPct < 0 ? 0 : sunPct > 200 ? 200 : sunPct) / 100.f;
            if (fstage == 0x09) cb.style[3] *= 0.4f;       // night airship: soft moonlight, facing much less apparent (TheSplitScreenGuy 2026-12-06)
        }
        if (fstage == 0x07) {                              // glacier: snow on the fighters' upward-facing parts
            cb.snow[0] = 0.65f;
            const float *nx = view.snowX, *am = view.snowAmt;
            const int nf = view.nSnow;
            for (int k = 0; k < nf; k++) {
                cb.snowF[k][0] = g_gameVp.TopLeftX + (nx[k] * 0.5f + 0.5f) * g_gameVp.Width;
                cb.snowF[k][1] = am[k];
            }
            cb.snow[1] = float(nf);
            cb.snow[2] = zoom;   // (Hero Clash zoom: the drips are off when zoomed out - normal_pass.hlsl)
        }
        const bool tintOn = g_tintPsObj && g_tintBlend && GetTickCount64() - g_tintTick < 250 && (g_tint[3] > 0.004f || g_tint[4] > 0.004f);
        if (tintOn) { cb.tint[0] = g_tint[0]; cb.tint[1] = g_tint[1]; cb.tint[2] = g_tint[2]; cb.tint[3] = g_tint[3]; cb.tint2[0] = g_tint[4]; }
        cb.extra[1] = 1e9f;   // no clip
        if (GetTickCount64() - g_clipTick < 200 && g_clipNdc > -1.5f && g_gameVp.Height > 0.f)
            cb.extra[1] = g_gameVp.TopLeftY + (1.f - g_clipNdc) * 0.5f * g_gameVp.Height;
        c->UpdateSubresource(g_cb, 0, nullptr, &cb, 0, 0);
        D3D11_VIEWPORT vp{0, 0, float(g_maskW), float(g_maskH), 0, 1};
        c->RSSetViewports(1, &vp);
        c->RSSetState(g_rimRs);
        float bf[4] = {0, 0, 0, 0};
        c->OMSetDepthStencilState(g_rimDs, 0);
        c->IASetInputLayout(nullptr);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(g_rimVsObj, nullptr, 0);
        c->GSSetShader(nullptr, nullptr, 0);
        c->PSSetConstantBuffers(5, 1, &g_cb);

        ID3D11Texture2D* tex = nullptr;
        if (normal && pct > 0.f && EnsureNormalRes(target, &tex)) {
            c->CopyResource(g_scene, tex);   // the fighters' colours, readable
            tex->Release();
            // pass 1: height
            const float zero[4] = {0, 0, 0, 0};
            c->ClearRenderTargetView(g_heightRtv, zero);
            c->OMSetRenderTargets(1, &g_heightRtv, nullptr);
            c->OMSetBlendState(nullptr, bf, 0xFFFFFFFF);
            ID3D11ShaderResourceView* in1[2] = {g_maskSrv, g_sceneSrv};
            c->PSSetShaderResources(0, 2, in1);
            c->PSSetShader(g_nHeightPs, nullptr, 0);
            t_Draw(c, 3, 0);
            // pass 2: normals + light, multiplied into the fighter pixels of the target itself (never painted from
            // the copy: a copy a few frames late put old frames into the fighters, the black "after image" ghosts of
            // 2026-12-20). Debug views 2 / 3 replace the colour instead.
            c->OMSetRenderTargets(1, &target, nullptr);
            const bool replaceDbg = g_debug == 2 || g_debug == 3;
            c->OMSetBlendState(replaceDbg ? g_noBlend : g_tintBlend, bf, 0xFFFFFFFF);
            ID3D11ShaderResourceView* in2[3] = {g_maskSrv, g_sceneSrv, g_heightSrv};
            c->PSSetShaderResources(0, 3, in2);
            c->PSSetShader(g_nLightPs, nullptr, 0);
            t_Draw(c, 3, 0);
            if (cb.snow[0] > 0.001f && g_nSnowPs && g_alphaBlend && !replaceDbg) {   // glacier: snow on top
                c->OMSetBlendState(g_alphaBlend, bf, 0xFFFFFFFF);
                c->PSSetShader(g_nSnowPs, nullptr, 0);
                t_Draw(c, 3, 0);
            }
            if (lightMode == 2) {   // "Normal maps + rim glow": the rim glow on top of the shaded fighters
                ID3D11ShaderResourceView* none2[3] = {};
                c->PSSetShaderResources(0, 3, none2);
                c->OMSetBlendState(g_rimBlend, bf, 0xFFFFFFFF);
                c->PSSetShader(g_rimPsObj, nullptr, 0);
                c->PSSetShaderResources(0, 1, &g_maskSrv);
                t_Draw(c, 3, 0);
            }
        } else {
            c->OMSetRenderTargets(1, &target, nullptr);
            c->OMSetBlendState(g_rimBlend, bf, 0xFFFFFFFF);
            c->PSSetShader(g_rimPsObj, nullptr, 0);
            c->PSSetShaderResources(0, 1, &g_maskSrv);
            t_Draw(c, 3, 0);
        }
        if (tintOn) {   // the fighter tint over everything the lighting did
            ID3D11ShaderResourceView* none3[3] = {};
            c->PSSetShaderResources(0, 3, none3);
            c->OMSetRenderTargets(1, &target, nullptr);
            c->OMSetBlendState(g_tintBlend, bf, 0xFFFFFFFF);
            c->PSSetShader(g_tintPsObj, nullptr, 0);
            c->PSSetShaderResources(0, 1, &g_maskSrv);
            t_Draw(c, 3, 0);
        }
        g_rimPasses++;

        ID3D11ShaderResourceView* none[3] = {};
        c->PSSetShaderResources(0, 3, none);
        c->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, oRtv, oDsv);
        c->RSSetViewports(nvp, oVp);
        c->RSSetState(oRs);
        c->OMSetBlendState(oBs, oBf, oMask);
        c->OMSetDepthStencilState(oDs, oRef);
        c->IASetInputLayout(oIl);
        c->IASetPrimitiveTopology(oTop);
        c->VSSetShader(oVs, nullptr, 0);
        c->PSSetShader(oPs, nullptr, 0);
        c->GSSetShader(oGs, nullptr, 0);
        c->PSSetShaderResources(0, 3, oSrv);
        c->PSSetConstantBuffers(5, 1, &oCb);
        for (auto* r : oRtv) if (r) r->Release();
        auto rel = [](IUnknown* u) { if (u) u->Release(); };
        rel(oDsv); rel(oRs); rel(oBs); rel(oDs); rel(oIl); rel(oVs); rel(oPs); rel(oGs); rel(oCb);
        for (auto* s : oSrv) rel(s);
    }
    target->Release();
}

// Before any draw: the fighters' target is done once the game draws to another one -> rim pass.
void MaybeRimPass(ID3D11DeviceContext* c) {
    if (!g_maskPending) return;
    ID3D11RenderTargetView* rt = nullptr;
    c->OMGetRenderTargets(1, &rt, nullptr);
    if (rt != g_maskTarget) RimPass(c);
    if (rt) rt->Release();
}

// ---- hot reload (development) -----------------------------------------------------------------------------
// When the source files exist (the PC checkout) they are recompiled whenever they change and swapped in live
// (d3dcompiler_47). Elsewhere the built-in bytecode is used.
using Compile47Fn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const void*, void*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
Compile47Fn Compiler() {
    static Compile47Fn compile = nullptr;
    if (!compile) {
        HMODULE m = LoadLibraryW(L"d3dcompiler_47.dll");
        if (m) compile = reinterpret_cast<Compile47Fn>(GetProcAddress(m, "D3DCompile"));
    }
    return compile;
}
bool Changed(const wchar_t* path, ULONGLONG& last) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fa)) return false;
    ULONGLONG wt = (ULONGLONG(fa.ftLastWriteTime.dwHighDateTime) << 32) | fa.ftLastWriteTime.dwLowDateTime;
    if (last == 0) { last = wt; return false; }   // the built-in bytecode is this version
    if (wt == last) return false;
    last = wt;
    return true;
}
std::vector<char> ReadAll(const wchar_t* path) {
    std::vector<char> src;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) return src;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) src.insert(src.end(), buf, buf + n);
    fclose(f);
    return src;
}
ID3DBlob* CompileSrc(const std::vector<char>& src, const char* name, const char* entry, const char* target) {
    Compile47Fn compile = Compiler();
    if (!compile || src.empty()) return nullptr;
    ID3DBlob *code = nullptr, *err = nullptr;
    if (FAILED(compile(src.data(), src.size(), name, nullptr, nullptr, entry, target, 0, 0, &code, &err))) {
        Logf("shaderfx: hot reload: %s %s failed: %s", name, entry, err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
        if (code) { code->Release(); code = nullptr; }
    }
    if (err) err->Release();
    return code;
}
// the HLSL sources for hot reload: <project>\src\party\ = <logs>\..\src\party\ (the dev PC only; elsewhere the files are missing and nothing reloads)
const wchar_t* SrcDir() { static const std::wstring d = partylog::Dir() + L"\\..\\src\\party\\"; return d.c_str(); }
void HotReload() {
    static ULONGLONG lastCheck = 0, lastSprite = 0, lastRim = 0, lastNormal = 0;
    ULONGLONG now = GetTickCount64();
    if (now - lastCheck < 1000) return;
    lastCheck = now;
    ID3D11Device* dev = nullptr;
    if (g_ourPs) g_ourPs->GetDevice(&dev);
    if (!dev) return;
    wchar_t p1[MAX_PATH], p2[MAX_PATH];
    swprintf_s(p1, L"%sfighter_ps.hlsl", SrcDir());
    swprintf_s(p2, L"%srim_pass.hlsl", SrcDir());
    // old shader objects are kept alive (a draw may still use them this frame): a few leaks while tuning
    if (Changed(p1, lastSprite)) {
        std::vector<char> src = ReadAll(p1);
        ID3DBlob* a = CompileSrc(src, "fighter_ps.hlsl", "main", "ps_5_0");
        ID3DBlob* b = CompileSrc(src, "fighter_ps.hlsl", "mainPal", "ps_5_0");
        ID3DBlob* d = CompileSrc(src, "fighter_ps.hlsl", "mainPalBoss", "ps_5_0");
        ID3D11PixelShader *pa = nullptr, *pb = nullptr, *pd = nullptr;
        if (a && b && d && SUCCEEDED(dev->CreatePixelShader(d->GetBufferPointer(), d->GetBufferSize(), nullptr, &pd)) && SUCCEEDED(dev->CreatePixelShader(a->GetBufferPointer(), a->GetBufferSize(), nullptr, &pa)) &&
            SUCCEEDED(dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &pb))) {
            g_ourPs = pa;
            g_ourPalPs = pb;
            g_ourBossPs = pd;
            for (auto& kv : g_repl) {
                uint32_t h = 0;
                if (kv.second && EarlyCode(kv.first, nullptr, nullptr, &h)) kv.second = h == kSpritePs ? g_ourPs : g_ourPalPs;
            }
            Logf("shaderfx: hot reload: fighter_ps.hlsl recompiled");
        }
        if (a) a->Release();
        if (b) b->Release();
        if (d) d->Release();
    }
    if (Changed(p2, lastRim)) {
        std::vector<char> src = ReadAll(p2);
        ID3DBlob* a = CompileSrc(src, "rim_pass.hlsl", "vs", "vs_5_0");
        ID3DBlob* b = CompileSrc(src, "rim_pass.hlsl", "ps", "ps_5_0");
        ID3D11VertexShader* va = nullptr;
        ID3D11PixelShader* pb = nullptr;
        if (a && b && SUCCEEDED(dev->CreateVertexShader(a->GetBufferPointer(), a->GetBufferSize(), nullptr, &va)) &&
            SUCCEEDED(dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &pb))) {
            g_rimVsObj = va;
            g_rimPsObj = pb;
            Logf("shaderfx: hot reload: rim_pass.hlsl recompiled");
        }
        if (a) a->Release();
        if (b) b->Release();
    }
    wchar_t p3[MAX_PATH];
    swprintf_s(p3, L"%snormal_pass.hlsl", SrcDir());
    if (Changed(p3, lastNormal)) {
        std::vector<char> src = ReadAll(p3);
        ID3DBlob* a = CompileSrc(src, "normal_pass.hlsl", "psHeight", "ps_5_0");
        ID3DBlob* b = CompileSrc(src, "normal_pass.hlsl", "psLight", "ps_5_0");
        ID3DBlob* d = CompileSrc(src, "normal_pass.hlsl", "psSnow", "ps_5_0");
        ID3D11PixelShader *pa = nullptr, *pb = nullptr, *pd = nullptr;
        if (a && b && d && SUCCEEDED(dev->CreatePixelShader(a->GetBufferPointer(), a->GetBufferSize(), nullptr, &pa)) &&
            SUCCEEDED(dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &pb)) &&
            SUCCEEDED(dev->CreatePixelShader(d->GetBufferPointer(), d->GetBufferSize(), nullptr, &pd))) {
            g_nHeightPs = pa;
            g_nLightPs = pb;
            g_nSnowPs = pd;
            Logf("shaderfx: hot reload: normal_pass.hlsl recompiled");
        }
        if (a) a->Release();
        if (b) b->Release();
        if (d) d->Release();
    }
    dev->Release();
}

// What a swapped draw has to put back afterwards.
struct Swap { ID3D11PixelShader* ps = nullptr; ID3D11RenderTargetView* rt = nullptr; ID3D11DepthStencilView* dsv = nullptr; bool mrt = false; };

// The fighter mask stays bound as render target 1 from one swapped draw to the next (2026-12-17, TheSplitScreenGuy: the shaders
// cost ~10 fps on the Steam Deck in Club Hotfoot). Binding [target, mask] before each of the ~1300-2100 sprite draws
// a frame and [target] after it made DXVK (Proton) end and restart its Vulkan render pass twice per draw; now the
// targets change only where a swapped draw meets another kind of draw. The real bound state is read back each time
// (no flag that a missed OMSetRenderTargets could make stale). party.ini [debug] mrtToggle=1 = the old way (A/B).
bool MrtToggle() {
    static ULONGLONG readAt = 0; static bool on = plat::DefMrtToggle() != 0;
    const ULONGLONG now = GetTickCount64();
    if (now - readAt > 2000 && !input::IniPath().empty()) { readAt = now; on = GetPrivateProfileIntW(L"debug", L"mrtToggle", plat::DefMrtToggle(), input::IniPath().c_str()) != 0; }
    return on;
}
// Before a draw that isn't ours: if the mask is still bound as target 1, drop it (the game's shader doesn't write it).
// 2026-12-19 (Deck: each target change restarts Proton's Vulkan render pass): a draw into the fighters' own target
// this frame keeps the mask on - the game's shaders have no second output, so they leave it as it is (DXVK masks the
// writes of outputs a shader lacks) - and only a draw into another target drops it. [debug] maskUnbind=1 = the old way.
bool MaskUnbindOld() {
    static ULONGLONG readAt = 0; static bool on = plat::DefMaskUnbind() != 0;
    const ULONGLONG now = GetTickCount64();
    if (now - readAt > 2000 && !input::IniPath().empty()) { readAt = now; on = GetPrivateProfileIntW(L"debug", L"maskUnbind", plat::DefMaskUnbind(), input::IniPath().c_str()) != 0; }
    return on;
}
void UnbindMask(ID3D11DeviceContext* c) {
    if (!g_maskRtv) return;
    ID3D11RenderTargetView* rts[2] = {};
    ID3D11DepthStencilView* dsv = nullptr;
    c->OMGetRenderTargets(2, rts, &dsv);
    const bool keep = rts[1] == g_maskRtv && rts[0] && rts[0] == g_maskTarget && g_maskPending && g_maskFrame == g_frameNo && FxOn() && !MaskUnbindOld();
    if (rts[1] == g_maskRtv && !keep) { c->OMSetRenderTargets(1, rts, dsv); g_cRtSet++; }
    for (auto* r : rts) if (r) r->Release();
    if (dsv) dsv->Release();
}

// Before a draw: our shader in place of the sprite shader, and the fighter mask as render target 1.
Swap SwapIn(ID3D11DeviceContext* c) {
    Swap sw;
    if (!FxOn()) { UnbindMask(c); g_cDrawOther++; return sw; }
    HotReload();
    CtxState& s = StateOf(c);
    ID3D11PixelShader* ours = ReplacementFor(s.ps);
    if (!ours) { UnbindMask(c); g_cDrawOther++; return sw; }
    g_cDrawOurs++;
    sw.ps = static_cast<ID3D11PixelShader*>(s.ps);
    if (ours == g_ourPalPs && g_ourBossPs && g_bossGlassUntil && GetTickCount64() < g_bossGlassUntil) ours = g_ourBossPs;
    c->PSSetShader(ours, nullptr, 0);
    g_cPsSet++;
    c->PSSetConstantBuffers(5, 1, &g_cb);
    if (g_fxCb) {
        if (g_fxVerUp != g_fxVer) {   // new effect-colour rows (atmos): upload once
            struct { uint32_t rows[32]; float boss[12]; } up = {};
            uint32_t (&rows)[32] = up.rows;
            float bn[11];
            AcquireSRWLockShared(&g_fxLock);
            memcpy(rows, g_fxRowsNow, sizeof(rows));
            memcpy(bn, g_bossNow, sizeof(bn));
            g_fxVerUp = g_fxVer;
            ReleaseSRWLockShared(&g_fxLock);
            up.boss[0] = g_gameVp.TopLeftX + (bn[0] * 0.5f + 0.5f) * g_gameVp.Width;
            up.boss[1] = g_gameVp.TopLeftY + (0.5f - bn[1] * 0.5f) * g_gameVp.Height;
            up.boss[2] = (std::max)(0.01f, bn[2] * 0.5f * g_gameVp.Width);
            up.boss[3] = (std::max)(0.01f, bn[3] * 0.5f * g_gameVp.Height);
            for (int k = 0; k < 4; k++) up.boss[4 + k] = bn[4 + k];
            up.boss[8] = float(GetTickCount64() % 240000ull) / 1000.f;
            for (int k = 0; k < 3; k++) up.boss[9 + k] = bn[8 + k];
            c->UpdateSubresource(g_fxCb, 0, nullptr, &up, 0, 0);
        }
        c->PSSetConstantBuffers(6, 1, &g_fxCb);
    }
    g_swapped++;
    ID3D11RenderTargetView* bound[2] = {};
    c->OMGetRenderTargets(2, bound, &sw.dsv);
    sw.rt = bound[0];
    const bool maskBound = bound[1] && bound[1] == g_maskRtv;
    if (bound[1]) bound[1]->Release();
    if (sw.rt && !gpuab::Off(gpuab::kNoMask) && EnsureMask(sw.rt)) {
        if (g_maskFrame != g_frameNo || g_maskTarget != sw.rt) {
            if (g_maskPending) RimPass(c);   // a different target: finish the last one first
            const float zero[4] = {0, 0, 0, 0};
            c->ClearRenderTargetView(g_maskRtv, zero);
            if (g_tracing) Logf("shaderfx trace: MASK CLEAR for target %p (before draw #%d)", sw.rt, g_traceN);
            UINT nvp = 1;
            c->RSGetViewports(&nvp, &g_gameVp);   // the game's picture inside the target (panel clip)
            if (nvp == 0) g_gameVp = {};
            g_maskFrame = g_frameNo;
            g_maskTarget = sw.rt;
            g_maskTarget->AddRef();
        }
        g_maskPending = true;
        const bool toggle = MrtToggle();
        if (!maskBound || bound[1] != g_maskRtv || toggle) {   // (EnsureMask may have made a new mask: compare again)
            ID3D11RenderTargetView* rts[2] = {sw.rt, g_maskRtv};
            c->OMSetRenderTargets(2, rts, sw.dsv);
            g_cRtSet++;
        }
        sw.mrt = toggle;   // the old way: back to [target] after the draw
    } else if (maskBound) {   // (no mask for this target: don't leave the old one on)
        c->OMSetRenderTargets(1, &sw.rt, sw.dsv);
        g_cRtSet++;
    }
    return sw;
}
void SwapOut(ID3D11DeviceContext* c, Swap& sw) {
    if (sw.ps) { c->PSSetShader(sw.ps, nullptr, 0); g_cPsSet++; }
    if (sw.mrt) { c->OMSetRenderTargets(1, &sw.rt, sw.dsv); g_cRtSet++; }
    if (sw.rt) sw.rt->Release();
    if (sw.dsv) sw.dsv->Release();
}

// The draw calls are inline-hooked inside d3d11.dll (the engine calls them through pointers it took before
// any vtable patch). The trampolines run the copied first instructions, then jump back.
thread_local ID3D11DeviceContext* t_lastCtx = nullptr;
volatile LONG g_drawTotal = 0;   // DrawCount (all threads)   // LastDrawContext
// The game's context keeps its method table inside the object, and d3d11 writes the original entries back
// there early in a match (seen 2026-12-17: PSSetShader / PSSetShaderResources / ... back to d3d11's own, so the
// fighter shader never saw the game's shader switches and the rim light, normal maps and stage effects on the
// fighters were gone). Each draw checks PSSetShader and puts every hook of that table back when it's undone.
bool Patch(void** vt, int idx, void* hook);
void KeepHooks(ID3D11DeviceContext* c) {
    void** vt = *reinterpret_cast<void***>(c);
    for (auto& h : g_vts) {
        if (h.vt != vt) continue;
        if (!h.hook[9] || vt[9] == h.hook[9]) return;
        int n = 0;
        for (int i = 0; i < 64; i++)
            if (h.hook[i] && vt[i] != h.hook[i] && Patch(vt, i, h.hook[i])) n++;
        static LONG logged = 0;
        if (InterlockedIncrement(&logged) <= 5) Logf("shaderfx: context %p: d3d11 undid our hooks - %d put back", (void*)c, n);
        return;
    }
}
// CPU time of each piece of the draw hooks (Deck 2026-12-19: the fighter shaders cost ~4 ms of render-thread CPU a
// frame and none of the mod's own timers saw it): the rim pass, SwapIn, the real draw call (for our swapped draws and
// for the others: DXVK's own CPU per draw), SwapOut. Per passAB step and per 10 s window. Render thread only.
enum HookT { kHtRim, kHtSwapIn, kHtDrawOurs, kHtDrawOther, kHtSwapOut, kHtN };
long long g_ht[gpuab::kPhases + 1][kHtN] = {};   // QPC ticks per step (last slot: no test)
long long g_htWin[kHtN] = {};
int g_htFrames[gpuab::kPhases + 1] = {}, g_htWinFrames = 0;
inline long long Qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
inline void HtAdd(int k, long long d) {
    const long ph = gpuab::g_phase;
    g_ht[ph >= 0 && ph < gpuab::kPhases ? ph : gpuab::kPhases][k] += d;
    g_htWin[k] += d;
}
extern void (*g_onBind)(ID3D11RenderTargetView*);   // (below: the two-monitor copies)
template <typename F> void TimedDraw(ID3D11DeviceContext* c, F draw) {
    auto* onX = g_onExec; if (onX) onX(c, false);   // GPU timer (menuovl): bracket the draw
    const long long t0 = Qpc();
    // Two monitors with the shaders off (Insert's vanilla look): the engine binds its targets through pointers it took before
    // our hooks, so HkOMSet only saw the binds our own passes make - with those off the noted target stayed on one of the
    // game's two, and screen 2 got the last frame's finished picture: match 1 (user 2026-12-21). The draw knows its target.
    if (g_onBind && !FxOn()) {
        ID3D11RenderTargetView* rt = nullptr;
        c->OMGetRenderTargets(1, &rt, nullptr);
        if (rt) { if (auto* f = g_onBind) f(rt); rt->Release(); }
    }
    MaybeRimPass(c);
    const long long t1 = Qpc();
    Swap sw = SwapIn(c);
    const long long t2 = Qpc();
    draw();
    const long long t3 = Qpc();
    if (onX) onX(c, true);
    const bool ours = sw.ps != nullptr;
    SwapOut(c, sw);
    const long long t4 = Qpc();
    HtAdd(kHtRim, t1 - t0); HtAdd(kHtSwapIn, t2 - t1); HtAdd(ours ? kHtDrawOurs : kHtDrawOther, t3 - t2); HtAdd(kHtSwapOut, t4 - t3);
}
void STDMETHODCALLTYPE HkDrawIdx(ID3D11DeviceContext* c, UINT cnt, UINT start, INT base) {
    KeepHooks(c);
    t_lastCtx = c; InterlockedIncrement(&g_drawTotal);
    TraceDraw(c, "DrawIndexed", cnt);
    TimedDraw(c, [&] { t_DrawIdx(c, cnt, start, base); });
}
void STDMETHODCALLTYPE HkDraw(ID3D11DeviceContext* c, UINT cnt, UINT start) {
    KeepHooks(c);
    t_lastCtx = c; InterlockedIncrement(&g_drawTotal);
    TraceDraw(c, "Draw", cnt);
    TimedDraw(c, [&] { t_Draw(c, cnt, start); });
}
void STDMETHODCALLTYPE HkDrawIdxInst(ID3D11DeviceContext* c, UINT cnt, UINT inst, UINT start, INT base, UINT si) {
    t_lastCtx = c; InterlockedIncrement(&g_drawTotal);
    TraceDraw(c, "DrawIndexedInstanced", cnt);
    auto* onX = g_onExec; if (onX) onX(c, false);   // GPU timer (menuovl): bracket the draw
    MaybeRimPass(c);
    UnbindMask(c);   // (never swapped: the mask must not stay bound as target 1)
    t_DrawIdxInst(c, cnt, inst, start, base, si);
    if (onX) onX(c, true);
}
void STDMETHODCALLTYPE HkDrawInst(ID3D11DeviceContext* c, UINT cnt, UINT inst, UINT start, UINT si) {
    t_lastCtx = c; InterlockedIncrement(&g_drawTotal);
    TraceDraw(c, "DrawInstanced", cnt);
    auto* onX = g_onExec; if (onX) onX(c, false);   // GPU timer (menuovl): bracket the draw
    MaybeRimPass(c);
    UnbindMask(c);
    t_DrawInst(c, cnt, inst, start, si);
    if (onX) onX(c, true);
}

// Inline hook: target's first `len` bytes must be whole, position-independent instructions (checked against
// `expect`); they move to a trampoline followed by a jump back to target + len.
// *orig is set before the target is changed: another thread may draw in between (release audit 2026-12-28).
void* InlineHook(uint8_t* target, const uint8_t* expect, size_t len, void* hook, const char* what, void** orig) {
    if (memcmp(target, expect, len) != 0) {
        char hex[3 * 24 + 1] = {};
        for (size_t i = 0; i < len && i < 24; i++) sprintf_s(hex + i * 3, 4, "%02X ", target[i]);
        Logf("shaderfx: %s: unexpected code at %p (%s), not hooked", what, target, hex);
        return nullptr;
    }
    auto* tr = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tr) return nullptr;
    memcpy(tr, target, len);
    uint8_t back[14] = {0xFF, 0x25, 0, 0, 0, 0};
    uint64_t to = reinterpret_cast<uint64_t>(target + len);
    memcpy(back + 6, &to, 8);
    memcpy(tr + len, back, 14);
    FlushInstructionCache(GetCurrentProcess(), tr, len + 14);
    InterlockedExchangePointer(orig, tr);
    uint8_t j[24];
    memset(j, 0x90, sizeof(j));
    j[0] = 0xFF; j[1] = 0x25; memset(j + 2, 0, 4);
    uint64_t h = reinterpret_cast<uint64_t>(hook);
    memcpy(j + 6, &h, 8);
    DWORD old = 0;
    VirtualProtect(target, len, PAGE_EXECUTE_READWRITE, &old);
    memcpy(target, j, len);
    VirtualProtect(target, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), target, len);
    Logf("shaderfx: %s inline-hooked at %p", what, target);
    return tr;
}
void HookDraws(void** vt) {
    static bool done = false;
    if (done) return;
    done = true;
    // d3d11.dll 10.0.19041 thunks: [sub rsp,N] mov rax,[rcx+X]; add rcx,0x9E30; then a CFG-guarded call / jump
    static const uint8_t kDrawIdx[] = {0x48, 0x83, 0xEC, 0x38, 0x48, 0x8B, 0x81, 0xF0, 0x04, 0x00, 0x00, 0x48, 0x81, 0xC1, 0x30, 0x9E, 0x00, 0x00};
    static const uint8_t kDraw[] = {0x48, 0x8B, 0x81, 0xF8, 0x04, 0x00, 0x00, 0x48, 0x81, 0xC1, 0x30, 0x9E, 0x00, 0x00};
    static const uint8_t kDrawIdxInst[] = {0x48, 0x83, 0xEC, 0x48, 0x44, 0x8B, 0x54, 0x24, 0x78, 0x48, 0x8B, 0x81, 0x48, 0x05, 0x00, 0x00};
    static const uint8_t kDrawInst[] = {0x48, 0x83, 0xEC, 0x38, 0x48, 0x8B, 0x81, 0x50, 0x05, 0x00, 0x00, 0x48, 0x81, 0xC1, 0x30, 0x9E, 0x00, 0x00};
    InlineHook(static_cast<uint8_t*>(vt[12]), kDrawIdx, sizeof(kDrawIdx), reinterpret_cast<void*>(&HkDrawIdx), "DrawIndexed", reinterpret_cast<void**>(&t_DrawIdx));
    InlineHook(static_cast<uint8_t*>(vt[13]), kDraw, sizeof(kDraw), reinterpret_cast<void*>(&HkDraw), "Draw", reinterpret_cast<void**>(&t_Draw));
    InlineHook(static_cast<uint8_t*>(vt[20]), kDrawIdxInst, sizeof(kDrawIdxInst), reinterpret_cast<void*>(&HkDrawIdxInst), "DrawIndexedInstanced", reinterpret_cast<void**>(&t_DrawIdxInst));
    InlineHook(static_cast<uint8_t*>(vt[21]), kDrawInst, sizeof(kDrawInst), reinterpret_cast<void*>(&HkDrawInst), "DrawInstanced", reinterpret_cast<void**>(&t_DrawInst));
    if (t_DrawIdx && t_Draw && t_DrawIdxInst && t_DrawInst) return;
    // Not Microsoft's d3d11.dll (Proton: DXVK, 2026-11-25): the early loader put draw stubs into the context's
    // function list before the game saw it; our hooks go in there, the originals become the "trampolines".
    // (A partial inline hook can't happen on DXVK: none of its code matches.)
    using DrawHooksFn = int (*)(void* const*, void**);
    HMODULE m = GetModuleHandleW(L"dinput8.dll");
    auto reg = m ? reinterpret_cast<DrawHooksFn>(GetProcAddress(m, "PartyEarly_DrawHooks")) : nullptr;
    void* hooks[4] = {reinterpret_cast<void*>(&HkDrawIdx), reinterpret_cast<void*>(&HkDraw),
                      reinterpret_cast<void*>(&HkDrawIdxInst), reinterpret_cast<void*>(&HkDrawInst)};
    void* origs[4] = {};
    if (!t_DrawIdx && !t_Draw && !t_DrawIdxInst && !t_DrawInst && reg && reg(hooks, origs) && origs[0] && origs[1] &&
        origs[2] && origs[3]) {
        t_DrawIdx = reinterpret_cast<DrawIdxFn>(origs[0]);
        t_Draw = reinterpret_cast<DrawFn>(origs[1]);
        t_DrawIdxInst = reinterpret_cast<DrawIdxInstFn>(origs[2]);
        t_DrawInst = reinterpret_cast<DrawInstFn>(origs[3]);
        Logf("shaderfx: draw hooks through the early loader's stubs (DXVK / Proton)");
    } else {
        Logf("shaderfx: draw hooks not possible (inline %d%d%d%d, early stubs %s) - fighter shaders off", t_DrawIdx != nullptr,
             t_Draw != nullptr, t_DrawIdxInst != nullptr, t_DrawInst != nullptr, reg ? "refused" : "missing");
    }
}
// RSSetViewports (context vtable 44; 2026-12-16): the two-monitor marker. simul.cpp records a 1x1 viewport at (7, 7)
// where one match's drawing ends and the next starts (the game records its drawing and issues the D3D calls later,
// all three matches in one bind of the render target); here, among the D3D calls, monitors.cpp copies the target and
// the marker is dropped (the real viewport follows it).
using VpFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, const D3D11_VIEWPORT*);
void (*g_vpMarker)(ID3D11DeviceContext*, int k) = nullptr;
void STDMETHODCALLTYPE HkVp(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* v) {
    if (n == 1 && v && v->Width == 1.f && v->Height == 1.f && v->TopLeftY == 7.f && v->TopLeftX >= 7.f && v->TopLeftX <= 13.f) {
        // This match's picture is finished and about to be copied, but the target stays bound for the next match, so
        // nothing has lit its fighters yet: do it now, with its own view (the next match then starts a clean mask).
        const int k = int(v->TopLeftX - 7.f) / 2;
        g_markerFrame = g_frameNo;
        if (g_maskPending && k >= 0 && k < kMainView) { g_viewUse = k; RimPass(c); g_viewUse = -1; }
        if (auto* f = g_vpMarker) f(c, k);   // (then set: the marker's one-pixel clear draws with it)
    }
    Orig<VpFn>(c, 44)(c, n, v);
}
// OMSetRenderTargets (vtable 33): the two-monitor copies need the match target the game last drew into (two textures
// taking turns; at a marker a different target is bound).
using OMSetFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
void (*g_onBind)(ID3D11RenderTargetView*) = nullptr;
void STDMETHODCALLTYPE HkOMSet(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* v, ID3D11DepthStencilView* ds) {
    if (n && v && v[0]) if (auto* f = g_onBind) f(v[0]);
    Orig<OMSetFn>(c, 33)(c, n, v, ds);
}
// ---- stall finder (Deck 2026-12-19) ----
// A 6-fighter Hotfoot frame on the Deck: render thread ~13 ms CPU + ~6 ms not running, GPU only ~50% busy at
// ~700 MHz = the CPU and GPU take turns: some call waits for the GPU each frame. These time every context call
// that can wait (Map, GetData, the copies, UpdateSubresource, Flush) and log counts, ms a frame and the slowest one.
enum StallK { kStMap, kStGetData, kStCopyRes, kStCopySub, kStUpdate, kStFlush, kStN };
const char* kStName[kStN] = {"Map", "GetData", "CopyResource", "CopySubresourceRegion", "UpdateSubresource", "Flush"};
long long g_stT[kStN] = {}, g_stMax[kStN] = {}; long g_stN[kStN] = {};
long long g_mapT[5] = {}; long g_mapN[5] = {};   // by D3D11_MAP (1 read .. 5 write no-overwrite; [0] = other)
char g_slowMap[200] = "";                          // the slowest Map this window: what it was
long long g_slowMapT = 0;
long long g_stPh[gpuab::kPhases + 1] = {};   // all of them together, per passAB step
inline void StAdd(int k, long long d) {
    g_stT[k] += d; g_stN[k]++; if (d > g_stMax[k]) g_stMax[k] = d;
    const long ph = gpuab::g_phase; g_stPh[ph >= 0 && ph < gpuab::kPhases ? ph : gpuab::kPhases] += d;
}
using MapFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*);
using GetDataFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Asynchronous*, void*, UINT, UINT);
using CopyResFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, ID3D11Resource*);
using CopySubFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, UINT, UINT, UINT, ID3D11Resource*, UINT, const D3D11_BOX*);
using UpdateFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT);
using FlushFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
void DescribeRes(ID3D11Resource* r, char* out, size_t n) {
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    r->GetType(&dim);
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
        ID3D11Buffer* b = nullptr; D3D11_BUFFER_DESC d{};
        if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&b))) && b) { b->GetDesc(&d); b->Release(); }
        sprintf_s(out, n, "buffer %u bytes usage %u bind 0x%X cpu 0x%X", d.ByteWidth, d.Usage, d.BindFlags, d.CPUAccessFlags);
    } else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
        ID3D11Texture2D* t = nullptr; D3D11_TEXTURE2D_DESC d{};
        if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) { t->GetDesc(&d); t->Release(); }
        sprintf_s(out, n, "texture %ux%u format %u usage %u bind 0x%X cpu 0x%X", d.Width, d.Height, d.Format, d.Usage, d.BindFlags, d.CPUAccessFlags);
    } else sprintf_s(out, n, "resource dim %d", int(dim));
}
HRESULT STDMETHODCALLTYPE HkMap(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, D3D11_MAP type, UINT flags, D3D11_MAPPED_SUBRESOURCE* m) {
    const long long t0 = Qpc();
    const HRESULT hr = Orig<MapFn>(c, 14)(c, r, sub, type, flags, m);
    const long long d = Qpc() - t0;
    StAdd(kStMap, d);
    const int mi = type == D3D11_MAP_READ ? 1 : type == D3D11_MAP_WRITE ? 2 : type == D3D11_MAP_READ_WRITE ? 3 : type == D3D11_MAP_WRITE_DISCARD ? 4 : 0;
    g_mapT[mi] += d; g_mapN[mi]++;
    if (d > g_slowMapT && r) {
        g_slowMapT = d;
        char desc[140]; DescribeRes(r, desc, sizeof(desc));
        sprintf_s(g_slowMap, "type %d flags 0x%X sub %u, %s", int(type), flags, sub, desc);
    }
    return hr;
}
// ---- GPU overlap (Deck 2026-12-19) ----
// The game spins on GetData (~22 000 calls a frame on the PC, ~25 000 on the Deck) until an event query says the GPU
// has finished: the CPU and GPU take turns, the GPU idles ~55% of the frame and the Deck's governor keeps its clock
// at ~700 of 1600 MHz (the TheSplitScreenGuy: a manual 1600 MHz clock helped). The queries turned out to be the game's GPU timing
// (TIMESTAMP_DISJOINT): with gpuOverlap on they are answered at once as "disjoint" (see HkGetData). An event query
// would count as done once the event ended one frame earlier is done (none seen in MvC2). Buffers stay safe: Map
// waits on its own for the GPU to finish with a resource. [debug] gpuOverlap=0 = off.
using EndFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Asynchronous*);
struct QInfo { ID3D11Asynchronous* q = nullptr; int type = -1; LONG endFrame = -1; ID3D11Asynchronous* prev = nullptr;
               long polls = 0, falses = 0, faked = 0; long long ageSum = 0; uintptr_t caller = 0; };
QInfo g_q[32];
int g_qN = 0;
ID3D11Asynchronous* g_evCur = nullptr; LONG g_evCurFrame = -1;
ID3D11Asynchronous* g_evPrevFrame = nullptr;   // the last event query ended in an earlier frame
bool g_overlap = plat::DefGpuOverlap() != 0;
long g_ovFaked = 0, g_ovPolls = 0;
QInfo* QOf(ID3D11Asynchronous* a) {
    for (int i = 0; i < g_qN; i++) if (g_q[i].q == a) return &g_q[i];
    if (g_qN >= 32) return nullptr;
    QInfo& e = g_q[g_qN++];
    e.q = a;
    ID3D11Query* qq = nullptr;
    if (SUCCEEDED(a->QueryInterface(__uuidof(ID3D11Query), reinterpret_cast<void**>(&qq))) && qq) {
        D3D11_QUERY_DESC d{}; qq->GetDesc(&d); e.type = int(d.Query); qq->Release();
    }
    return &e;
}
void STDMETHODCALLTYPE HkEnd(ID3D11DeviceContext* c, ID3D11Asynchronous* a) {
    Orig<EndFn>(c, 28)(c, a);
    if (!a || c != g_immCtx) return;   // (deferred contexts record on other threads)
    QInfo* e = QOf(a);
    if (!e) return;
    e->endFrame = g_frameNo;
    if (e->type == D3D11_QUERY_EVENT) {
        if (g_evCurFrame != g_frameNo) { g_evPrevFrame = g_evCur; g_evCurFrame = g_frameNo; }
        e->prev = g_evPrevFrame;   // (the game keeps its queries: plain pointers, checked against the table below)
        g_evCur = a;
    }
}
HRESULT STDMETHODCALLTYPE HkGetData(ID3D11DeviceContext* c, ID3D11Asynchronous* a, void* p, UINT n, UINT f) {
    const long long t0 = Qpc();
    HRESULT hr = Orig<GetDataFn>(c, 29)(c, a, p, n, f);
    QInfo* e = a && c == g_immCtx ? QOf(a) : nullptr;
    if (e) {
        e->polls++; g_ovPolls++;
        if (!e->caller) e->caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        if (e->endFrame >= 0) e->ageSum += g_frameNo - e->endFrame;
        if (hr == S_FALSE) {
            e->falses++;
            // PC + Deck 2026-12-19: the spin is on TIMESTAMP_DISJOINT queries (the game's GPU timing, called from
            // the exe +0x2BCD74), ~21 000 polls a frame, each frame waiting for the GPU to finish all of it. Answered
            // at once as "disjoint" (the timing is invalid this frame: a GPU timer then skips its timestamps), the
            // game goes on and the GPU works while the CPU builds the next frame.
            static HMODULE exe = GetModuleHandleW(nullptr);
            HMODULE from = nullptr;   // (the game's own queries only: the mod's GPU timer, menuovl, uses these too)
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(_ReturnAddress()), &from);
            if (g_overlap && g_session && from == exe && e->type == D3D11_QUERY_TIMESTAMP_DISJOINT && p && n >= sizeof(D3D11_QUERY_DATA_TIMESTAMP_DISJOINT)) {
                auto* d = static_cast<D3D11_QUERY_DATA_TIMESTAMP_DISJOINT*>(p);
                d->Frequency = 1000000000ull;
                d->Disjoint = TRUE;
                hr = S_OK;
                e->faked++; g_ovFaked++;
            } else if (g_overlap && g_session && e->type == D3D11_QUERY_EVENT && p && n >= sizeof(BOOL) && e->prev && e->prev != a) {
                bool known = false;
                for (int i = 0; i < g_qN && !known; i++) known = g_q[i].q == e->prev;
                BOOL done = FALSE;
                if (known && Orig<GetDataFn>(c, 29)(c, e->prev, &done, sizeof(done), 0) == S_OK && done) {
                    *static_cast<BOOL*>(p) = TRUE;
                    hr = S_OK;
                    e->faked++; g_ovFaked++;
                }
            }
        }
    }
    StAdd(kStGetData, Qpc() - t0);
    return hr;
}
void LogQueries(int frames) {
    if (frames <= 0 || !g_qN) return;
    char line[1600]; int k = 0;   // (2026-12-19: was 900 with "k < 780" - one more entry overran it: sprintf_s fast-failed the game)
    for (int i = 0; i < g_qN && k < int(sizeof(line)) - 400; i++) {
        QInfo& e = g_q[i];
        if (!e.polls || e.polls < 60) continue;   // (only the ones polled about every 10th frame or more)
        HMODULE mod = nullptr; char mn[MAX_PATH] = "?";
        if (e.caller && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(e.caller), &mod) && mod)
            GetModuleFileNameA(mod, mn, MAX_PATH);
        const char* bn = strrchr(mn, '\\') ? strrchr(mn, '\\') + 1 : mn;
        k += sprintf_s(line + k, sizeof(line) - k, "%s[type %d: %.0f polls, %.0f not done, %.1f answered early a frame, age %.2f frames, from %s+0x%llX]",
                       k ? " " : "", e.type, double(e.polls) / frames, double(e.falses) / frames, double(e.faked) / frames,
                       e.polls ? double(e.ageSum) / e.polls : 0.0, bn, mod ? (unsigned long long)(e.caller - reinterpret_cast<uintptr_t>(mod)) : 0ull);
    }
    if (k) Logf("shaderfx: queries polled: %s | gpuOverlap %s", line, g_overlap ? "on" : "off");
    for (int i = 0; i < g_qN; i++) { g_q[i].polls = g_q[i].falses = g_q[i].faked = 0; g_q[i].ageSum = 0; }
    g_ovFaked = g_ovPolls = 0;
    const std::wstring ini = input::IniPath();
    g_overlap = ini.empty() ? plat::DefGpuOverlap() != 0 : GetPrivateProfileIntW(L"debug", L"gpuOverlap", plat::DefGpuOverlap(), ini.c_str()) != 0;
}
void STDMETHODCALLTYPE HkCopyRes(ID3D11DeviceContext* c, ID3D11Resource* d, ID3D11Resource* s) {
    const long long t0 = Qpc(); Orig<CopyResFn>(c, 47)(c, d, s); StAdd(kStCopyRes, Qpc() - t0);
}
void STDMETHODCALLTYPE HkCopySub(ID3D11DeviceContext* c, ID3D11Resource* d, UINT ds, UINT x, UINT y, UINT z, ID3D11Resource* s, UINT ss, const D3D11_BOX* b) {
    const long long t0 = Qpc(); Orig<CopySubFn>(c, 46)(c, d, ds, x, y, z, s, ss, b); StAdd(kStCopySub, Qpc() - t0);
}
void STDMETHODCALLTYPE HkUpdate(ID3D11DeviceContext* c, ID3D11Resource* d, UINT ds, const D3D11_BOX* b, const void* p, UINT rp, UINT dp) {
    const long long t0 = Qpc(); Orig<UpdateFn>(c, 48)(c, d, ds, b, p, rp, dp); StAdd(kStUpdate, Qpc() - t0);
}
void STDMETHODCALLTYPE HkFlush(ID3D11DeviceContext* c) {
    const long long t0 = Qpc(); Orig<FlushFn>(c, 111)(c); StAdd(kStFlush, Qpc() - t0);
}
void LogStalls(int frames) {
    if (frames <= 0) return;
    LARGE_INTEGER qf; QueryPerformanceFrequency(&qf);
    const double ms = 1000.0 / double(qf.QuadPart);
    char line[700]; int k = 0;
    for (int i = 0; i < kStN; i++)
        k += sprintf_s(line + k, sizeof(line) - k, "%s%s %.1f/frame %.2f ms/frame (max %.2f)", i ? ", " : "", kStName[i],
                       double(g_stN[i]) / frames, g_stT[i] * ms / frames, g_stMax[i] * ms);
    Logf("shaderfx: calls that can wait for the GPU: %s", line);
    Logf("shaderfx: Map by type, ms/frame (count/frame): read %.2f (%.1f), write %.2f (%.1f), read-write %.2f (%.1f), write-discard %.2f (%.1f), "
         "no-overwrite/other %.2f (%.1f) | slowest Map %.2f ms: %s",
         g_mapT[1] * ms / frames, double(g_mapN[1]) / frames, g_mapT[2] * ms / frames, double(g_mapN[2]) / frames, g_mapT[3] * ms / frames,
         double(g_mapN[3]) / frames, g_mapT[4] * ms / frames, double(g_mapN[4]) / frames, g_mapT[0] * ms / frames, double(g_mapN[0]) / frames,
         g_slowMapT * ms, g_slowMap[0] ? g_slowMap : "-");
    for (int i = 0; i < kStN; i++) { g_stT[i] = g_stMax[i] = 0; g_stN[i] = 0; }
    for (int i = 0; i < 5; i++) { g_mapT[i] = 0; g_mapN[i] = 0; }
    g_slowMapT = 0; g_slowMap[0] = 0;
}
LONG g_traceExec = 0;
volatile LONG g_execTotal = 0, g_execThread = 0;   // ExecCount / ExecThread (monitors.cpp diagnostics)
void (*g_afterExec)(long n) = nullptr;            // SetAfterExec
void STDMETHODCALLTYPE HkExec(ID3D11DeviceContext* c, ID3D11CommandList* cl, BOOL restore) {
    if (g_tracing) g_traceExec++;
    InterlockedExchange(&g_execThread, LONG(GetCurrentThreadId()));
    // GPU frame timer (menuovl): the game records its frame in command lists and plays them back here on the
    // immediate context; a timestamp pair around each playback = the GPU's busy time on it (Present-to-Present
    // timing measured the frame period: 16.67 ms on every stage).
    auto* on = g_onExec;
    if (on) on(c, false);
    Orig<ExecFn>(c, 58)(c, cl, restore);
    if (on) on(c, true);
    const long n = InterlockedIncrement(&g_execTotal);
    if (auto* a = g_afterExec) a(n);
}

uintptr_t ReadPtr(void* base, size_t off) {
    __try {
        return *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(base) + off);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// ---- D3DCompile capture (d3dcompiler_43: the emulators compile their HLSL at run time) -------------------
// Inline 14-byte absolute jump over the export; the hook puts the original bytes back around the real call.
using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const void*, void*, LPCSTR, LPCSTR, UINT, UINT, void**, void**);
CompileFn g_compile = nullptr;
uint8_t g_compileOrig[14], g_compileJmp[14];
CRITICAL_SECTION g_compileCs;
LONG g_nCompile = 0;
void WriteCode(void* at, const uint8_t* b, size_t n) {
    DWORD old = 0;
    VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy(at, b, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
}
void SaveText(const wchar_t* name, const void* p, size_t n) {
    CreateDirectoryW(ShaderDir(), nullptr);
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%s\\%s", ShaderDir(), name);
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") == 0 && f) { fwrite(p, 1, n, f); fclose(f); }
}
HRESULT WINAPI HkCompile(LPCVOID src, SIZE_T len, LPCSTR name, const void* defs, void* inc, LPCSTR entry, LPCSTR target,
                         UINT f1, UINT f2, void** code, void** errs) {
    EnterCriticalSection(&g_compileCs);
    WriteCode(reinterpret_cast<void*>(g_compile), g_compileOrig, 14);
    HRESULT hr = g_compile(src, len, name, defs, inc, entry, target, f1, f2, code, errs);
    WriteCode(reinterpret_cast<void*>(g_compile), g_compileJmp, 14);
    LeaveCriticalSection(&g_compileCs);
    __try {
        uint32_t h = Fnv(src, len);
        wchar_t fn[96];
        swprintf_s(fn, L"src_%hs_%08X.hlsl", target ? target : "x", h);
        SaveText(fn, src, len);
        LONG n = InterlockedIncrement(&g_nCompile);
        if (n <= 200) Logf("shaderfx: D3DCompile #%ld %s entry %s target %s (%zu bytes) -> %08X", n, name ? name : "-",
                           entry ? entry : "-", target ? target : "-", size_t(len), h);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return hr;
}
void HookCompile() {
    static bool done = false;
    if (done) return;
    HMODULE m = GetModuleHandleW(L"d3dcompiler_43.dll");
    if (!m) return;
    done = true;
    g_compile = reinterpret_cast<CompileFn>(GetProcAddress(m, "D3DCompile"));
    if (!g_compile) { Logf("shaderfx: d3dcompiler_43 has no D3DCompile"); return; }
    InitializeCriticalSection(&g_compileCs);
    memcpy(g_compileOrig, reinterpret_cast<void*>(g_compile), 14);
    uint8_t j[14] = {0xFF, 0x25, 0, 0, 0, 0};
    uint64_t to = reinterpret_cast<uint64_t>(&HkCompile);
    memcpy(j + 6, &to, 8);
    memcpy(g_compileJmp, j, 14);
    WriteCode(reinterpret_cast<void*>(g_compile), g_compileJmp, 14);
    Logf("shaderfx: D3DCompile (d3dcompiler_43) hooked at %p", g_compile);
}

bool Patch(void** vt, int idx, void* hook) {
    if (vt[idx] == hook) return true;
    Hooked* e = nullptr;
    for (auto& h : g_vts) if (h.vt == vt) { e = &h; break; }
    if (!e) for (auto& h : g_vts) if (!h.vt) { e = &h; break; }
    if (!e) return false;
    DWORD old = 0;
    if (!VirtualProtect(&vt[idx], sizeof(void*), PAGE_READWRITE, &old)) return false;
    e->orig[idx] = vt[idx];
    e->hook[idx] = hook;
    e->vt = vt;
    InterlockedExchangePointer(&vt[idx], hook);
    VirtualProtect(&vt[idx], sizeof(void*), old, &old);
    return true;
}

}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }

bool Install() {
    HookCompile();   // as soon as d3dcompiler_43 is loaded (called again from the watcher loop)
    if (g_installed) return true;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr) || !dev || !ctx) {
        Logf("shaderfx: dummy device failed 0x%08lX", hr);
        if (ctx) ctx->Release();
        if (dev) dev->Release();
        return false;
    }
    void** dvt = *reinterpret_cast<void***>(dev);
    void** cvt = *reinterpret_cast<void***>(ctx);
    // With the early loader (dinput8.dll) shader creation is already captured there: leave those slots alone.
    bool early = EarlyLoaded();
    bool ok = (early || (Patch(dvt, 12, reinterpret_cast<void*>(&HkCreateVs)) && Patch(dvt, 15, reinterpret_cast<void*>(&HkCreatePs)))) &&
              Patch(cvt, 8, reinterpret_cast<void*>(&HkSetSrv)) && Patch(cvt, 9, reinterpret_cast<void*>(&HkSetPs)) &&
              Patch(cvt, 11, reinterpret_cast<void*>(&HkSetVs));
    Logf("shaderfx: D3D11 hooks %s (device vtable %p, context vtable %p)", ok ? "installed" : "FAILED", dvt, cvt);
    ctx->Release();
    dev->Release();
    InterlockedExchange(&g_installed, ok ? 1 : 0);
    return ok;
}

// The game's own device / immediate context can have other vtables than the dummy (wrappers): hook those too,
// found through one of its textures (gfx::D3DDevice).
void HookGameDevice() {
    static bool done = false;
    if (done) return;
    void* tex = nullptr;
    for (uint32_t id = 0x10; id < 0x1000 && !tex; id++) tex = gfx::EngineTexture(id);
    if (!tex) return;
    ID3D11Device* dev = gfx::D3DDevice(tex);
    if (!dev) return;
    done = true;
    ID3D11DeviceContext* ctx = nullptr;
    dev->GetImmediateContext(&ctx);
    void** dvt = *reinterpret_cast<void***>(dev);
    void** cvt = ctx ? *reinterpret_cast<void***>(ctx) : nullptr;
    bool devNew = dvt[15] != reinterpret_cast<void*>(&HkCreatePs), ctxNew = cvt && cvt[9] != reinterpret_cast<void*>(&HkSetPs);
    if (cvt) {   // where the context's methods live (module + offset)
        for (int k : {8, 9, 12, 13, 20, 21, 58}) {
            HMODULE mod = nullptr;
            char mn[MAX_PATH] = "?";
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(cvt[k]), &mod) && mod)
                GetModuleFileNameA(mod, mn, MAX_PATH);
            Logf("shaderfx: game context vtable[%d] = %p (%s +0x%llX)", k, cvt[k], strrchr(mn, '\\') ? strrchr(mn, '\\') + 1 : mn,
                 mod ? (unsigned long long)(reinterpret_cast<uintptr_t>(cvt[k]) - reinterpret_cast<uintptr_t>(mod)) : 0ull);
        }
    }
    if (devNew && !EarlyLoaded()) {
        Patch(dvt, 12, reinterpret_cast<void*>(&HkCreateVs));
        Patch(dvt, 15, reinterpret_cast<void*>(&HkCreatePs));
    }
    if (ctxNew) {
        Patch(cvt, 8, reinterpret_cast<void*>(&HkSetSrv));
        Patch(cvt, 9, reinterpret_cast<void*>(&HkSetPs));
        Patch(cvt, 11, reinterpret_cast<void*>(&HkSetVs));
        Patch(cvt, 58, reinterpret_cast<void*>(&HkExec));
    }
    g_immCtx = ctx;   // (kept: the game's own immediate context lives as long as its device)
    if (cvt) {   // stall finder (any vtable state: Patch is a no-op when already ours)
        Patch(cvt, 14, reinterpret_cast<void*>(&HkMap));
        Patch(cvt, 28, reinterpret_cast<void*>(&HkEnd));
        Patch(cvt, 29, reinterpret_cast<void*>(&HkGetData));
        Patch(cvt, 46, reinterpret_cast<void*>(&HkCopySub));
        Patch(cvt, 47, reinterpret_cast<void*>(&HkCopyRes));
        Patch(cvt, 48, reinterpret_cast<void*>(&HkUpdate));
        Patch(cvt, 111, reinterpret_cast<void*>(&HkFlush));
        Logf("shaderfx: stall finder hooks on the game context (Map, GetData, copies, UpdateSubresource, Flush)");
    }
    if (cvt) HookDraws(cvt);   // the draw thunks themselves (inline)
    // our replacement sprite shader + its constants (fighter_ps.hlsl, compiled at build time)
    if (!g_ourPs) {
        HRESULT h1 = dev->CreatePixelShader(g_fighterPs, sizeof(g_fighterPs), nullptr, &g_ourPs);
        if (SUCCEEDED(h1)) h1 = dev->CreatePixelShader(g_fighterPalPs, sizeof(g_fighterPalPs), nullptr, &g_ourPalPs);
        if (SUCCEEDED(h1)) h1 = dev->CreatePixelShader(g_fighterBossPs, sizeof(g_fighterBossPs), nullptr, &g_ourBossPs);
        if (SUCCEEDED(h1)) h1 = dev->CreateVertexShader(g_rimVs, sizeof(g_rimVs), nullptr, &g_rimVsObj);
        if (SUCCEEDED(h1)) h1 = dev->CreatePixelShader(g_rimPs, sizeof(g_rimPs), nullptr, &g_rimPsObj);
        if (SUCCEEDED(h1)) h1 = dev->CreatePixelShader(g_rimTintPs, sizeof(g_rimTintPs), nullptr, &g_tintPsObj);
        if (SUCCEEDED(h1)) MakeRimRes(dev);
        if (SUCCEEDED(h1)) h1 = dev->CreatePixelShader(g_normalHPs, sizeof(g_normalHPs), nullptr, &g_nHeightPs);
        if (SUCCEEDED(h1)) h1 = dev->CreatePixelShader(g_normalLPs, sizeof(g_normalLPs), nullptr, &g_nLightPs);
        if (SUCCEEDED(h1)) h1 = dev->CreatePixelShader(g_normalSPs, sizeof(g_normalSPs), nullptr, &g_nSnowPs);
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = sizeof(LightCbFull);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        HRESULT h2 = dev->CreateBuffer(&bd, nullptr, &g_cb);
        bd.ByteWidth = sizeof(g_fxRowsNow) + 12 * sizeof(float);
        if (SUCCEEDED(h2)) h2 = dev->CreateBuffer(&bd, nullptr, &g_fxCb);
        if (FAILED(h1) || FAILED(h2)) {
            Logf("shaderfx: our shader could not be created (0x%08lX / 0x%08lX)", h1, h2);
            if (g_ourPs) { g_ourPs->Release(); g_ourPs = nullptr; }
        } else {
            Logf("shaderfx: fighter shader ready (%zu bytes)%s", sizeof(g_fighterPs),
                 EarlyLoaded() ? "" : " - but the early loader (dinput8.dll) is missing, so it can't be used");
        }
    }
    Logf("shaderfx: game device %p (vtable %p, %s), context %p (vtable %p, %s)", dev, dvt, devNew ? "hooked" : "already",
         ctx, cvt, ctxNew ? "hooked" : "already");
    if (ctx) ctx->Release();
    dev->Release();
}

void UpdateFighterTiles() {
    HookGameDevice();
    std::vector<uintptr_t> v;
    v.reserve(2048);
    for (uint32_t id = 0x10; id < 0x400; id++) {
        void* t = gfx::EngineTexture(id);
        if (!t) continue;
        uintptr_t a = ReadPtr(t, 0x48), b = ReadPtr(t, 0x80);
        if (a) v.push_back(a);
        if (b) v.push_back(b);
    }
    std::sort(v.begin(), v.end());
    AcquireSRWLockExclusive(&g_tileLock);
    g_tiles.swap(v);
    ReleaseSRWLockExclusive(&g_tileLock);
}

namespace {
// Copies [p, p+n) into out if readable.
bool SafeCopy(const uint8_t* p, size_t n, std::vector<uint8_t>& out) {
    out.resize(n);
    __try {
        memcpy(out.data(), p, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
}  // namespace

// Ctrl+Shift+F7: every DXBC shader blob found in committed private / image memory -> logs\shaders\mem_*.dxbc
// (the game's shaders were created before the hooks; MT Framework keeps the unpacked package in memory).
void DumpMemoryShaders() {
    CreateDirectoryW(ShaderDir(), nullptr);
    MEMORY_BASIC_INFORMATION mbi;
    uint8_t* a = nullptr;
    int found = 0, saved = 0;
    std::vector<uint8_t> buf;
    while (VirtualQuery(a, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        uint8_t* base = static_cast<uint8_t*>(mbi.BaseAddress);
        size_t size = mbi.RegionSize;
        bool readable = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
                        (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE));
        if (readable && size < (512u << 20) && SafeCopy(base, size, buf)) {
            for (size_t i = 0; i + 32 <= size; i += 4) {
                if (buf[i] != 'D' || buf[i + 1] != 'X' || buf[i + 2] != 'B' || buf[i + 3] != 'C') continue;
                uint32_t total = *reinterpret_cast<uint32_t*>(&buf[i + 24]);
                if (total < 64 || total > (1u << 20) || i + total > size) continue;
                found++;
                uint32_t h = Fnv(&buf[i], total);
                const char* kind = "xx";
                uint32_t cc = *reinterpret_cast<uint32_t*>(&buf[i + 28]);
                for (uint32_t k = 0; k < cc && k < 16; k++) {
                    uint32_t off = *reinterpret_cast<uint32_t*>(&buf[i + 32 + 4 * k]);
                    if (off + 12 > total) break;
                    const uint8_t* t = &buf[i + off];
                    if ((t[0] == 'S' && t[1] == 'H' && (t[2] == 'D' || t[2] == 'E') && t[3] == 'R') ||
                        (t[0] == 'S' && t[1] == 'H' && t[2] == 'E' && t[3] == 'X')) {
                        uint32_t ver = *reinterpret_cast<const uint32_t*>(t + 8);
                        kind = (ver >> 16) == 0 ? "ps" : (ver >> 16) == 1 ? "vs" : "ot";
                    }
                }
                wchar_t path[MAX_PATH];
                swprintf_s(path, L"%s\\mem_%hs_%08X.dxbc", ShaderDir(), kind, h);
                if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
                    FILE* f = nullptr;
                    if (_wfopen_s(&f, path, L"wb") == 0 && f) { fwrite(&buf[i], 1, total, f); fclose(f); saved++; }
                }
                i += (total - 4) & ~size_t(3);
            }
        }
        a = base + size;
        if (reinterpret_cast<uintptr_t>(a) >= 0x7FFFFFFF0000ull) break;
    }
    Logf("shaderfx: memory scan: %d DXBC blobs, %d new files in logs\\shaders", found, saved);
}

void RequestTrace() {
    // what the engine texture objects of a few fighter tiles hold (to match against the bound views)
    for (uint32_t id : {0x10u, 0x11u, 0x40u, 0x100u, 0xC10u, 0xFFFu}) {
        void* t = gfx::EngineTexture(id);
        if (!t) { Logf("shaderfx: tex 0x%03X: none", id); continue; }
        char b[400]; int n = 0;
        for (size_t off = 0; off < 0xC0; off += 8) {
            uintptr_t p = ReadPtr(t, off);
            if (p > 0x10000 && p < 0x7FFFFFFFFFFFull) n += _snprintf_s(b + n, sizeof(b) - n, _TRUNCATE, " +%02zX=%llX", off, (unsigned long long)p);
        }
        Logf("shaderfx: tex 0x%03X obj %p:%s", id, t, b);
    }
    InterlockedExchange(&g_traceReq, 1);
    Logf("shaderfx: trace requested (%ld pixel / %ld vertex shaders seen so far, %zu fighter views)", g_nPs, g_nVs, g_tiles.size());
}

void* LastDrawContext() { return t_lastCtx; }
void KeepLightView(int k) {
    if (k < 0) k = kMainView;
    if (k >= kViews) return;
    const LightView v = LiveView();
    AcquireSRWLockExclusive(&g_viewLock);
    g_views[k] = v;
    ReleaseSRWLockExclusive(&g_viewLock);
}
long ExecCount() { return g_execTotal; }
long DrawCount() { return g_drawTotal; }
unsigned long ExecThread() { return unsigned long(g_execThread); }
void SetAfterExec(void (*fn)(long n)) { g_afterExec = fn; }
void SetViewportMarker(void (*fn)(ID3D11DeviceContext*, int k), void (*bind)(ID3D11RenderTargetView*), ID3D11DeviceContext* ctx) {
    g_vpMarker = fn;
    g_onBind = bind;
    if (ctx) {   // (HookGameDevice only runs once a party match is on: the two-monitor split needs it sooner)
        void** cvt = *reinterpret_cast<void***>(ctx);
        if (cvt[44] != reinterpret_cast<void*>(&HkVp)) {
            const bool ok = Patch(cvt, 44, reinterpret_cast<void*>(&HkVp)) && Patch(cvt, 33, reinterpret_cast<void*>(&HkOMSet));
            Logf("shaderfx: RSSetViewports %s (context %p; two-monitor marker)", ok ? "hooked" : "NOT hooked", (void*)ctx);
        }
    }
}
bool TakeHookTimes(int phase, double out[6]) {
    if (phase < 0 || phase >= gpuab::kPhases || !g_htFrames[phase]) return false;
    LARGE_INTEGER qf; QueryPerformanceFrequency(&qf);
    const double f = 1000.0 / double(qf.QuadPart) / g_htFrames[phase];
    for (int k = 0; k < kHtN; k++) { out[k] = g_ht[phase][k] * f; g_ht[phase][k] = 0; }
    out[5] = g_stPh[phase] * f; g_stPh[phase] = 0;
    g_htFrames[phase] = 0;
    return true;
}
void OnPresent() {
    InterlockedIncrement(&g_frameNo);
    {
        const long ph = gpuab::g_phase;
        g_htFrames[ph >= 0 && ph < gpuab::kPhases ? ph : gpuab::kPhases]++;
        g_htWinFrames++;
    }
    // a mask nobody finished this frame (the fighters' target was still bound at Present): drop it rather
    // than light the next frame's picture with it
    if (g_maskPending) {
        g_maskPending = false;
        if (g_maskTarget) { g_maskTarget->Release(); g_maskTarget = nullptr; }
    }
    static LONG lastSwapLog = 0;
    if (g_swapped && g_frameNo - lastSwapLog >= 600) {   // every ~10 s: how many draws used our shader
        lastSwapLog = g_frameNo;
        Logf("shaderfx: our sprite shader drew %ld times, rim pass ran %ld times in the last ~600 frames", g_swapped, g_rimPasses);
        Logf("shaderfx: per frame: %.0f draws with ours, %.0f others, %.1f pixel-shader changes and %.1f render-target changes of ours%s",
             g_cDrawOurs / 600.0, g_cDrawOther / 600.0, g_cPsSet / 600.0, g_cRtSet / 600.0, FxLazy() ? "" : " (old swap)");
        g_cDrawOurs = g_cDrawOther = g_cPsSet = g_cRtSet = 0;
        if (g_htWinFrames) {
            LARGE_INTEGER qf; QueryPerformanceFrequency(&qf);
            const double f = 1000.0 / double(qf.QuadPart) / g_htWinFrames;
            Logf("shaderfx: draw hooks, CPU ms a frame: rim pass %.2f, swap in (+ rim on a target change) %.2f, our draws in d3d11 %.2f, "
                 "other draws in d3d11 %.2f, swap out %.2f", g_htWin[kHtRim] * f, g_htWin[kHtSwapIn] * f, g_htWin[kHtDrawOurs] * f,
                 g_htWin[kHtDrawOther] * f, g_htWin[kHtSwapOut] * f);
        }
        LogStalls(g_htWinFrames);
        LogQueries(g_htWinFrames);
        for (auto& v : g_htWin) v = 0;
        g_htWinFrames = 0;
        g_swapped = 0;
        g_rimPasses = 0;
    }
    if (g_tracing) {
        InterlockedExchange(&g_tracing, 0);
        Logf("shaderfx: trace done, %d draws, %d with a fighter tile, %ld PSSetShader, %ld ExecuteCommandList", g_traceN,
             g_traceFighter, g_traceSetPs, g_traceExec);
    }
    if (InterlockedExchange(&g_traceReq, 0)) {
        g_traceN = 0;
        g_traceFighter = 0;
        g_traceSetPs = 0;
        g_traceExec = 0;
        InterlockedExchange(&g_tracing, 1);
    }
}

void SetFighterTint(float r, float g, float b, float amount, float glow) {
    g_tint[0] = r; g_tint[1] = g; g_tint[2] = b; g_tint[3] = amount; g_tint[4] = glow;
    g_tintTick = GetTickCount64();
}
void SetBossGlass(const float v[11]) {
    AcquireSRWLockExclusive(&g_fxLock);
    memcpy(g_bossNow, v, sizeof(g_bossNow));
    InterlockedIncrement(&g_fxVer);   // (its clock moves every frame)
    g_bossGlassUntil = v[4] > 0.f || v[7] > 0.f ? GetTickCount64() + 250 : 0;   // armor or flash to draw
    ReleaseSRWLockExclusive(&g_fxLock);
}
void SetFxRows(const uint16_t* rows, int n) {
    uint32_t r[32] = {};
    for (int k = 0; k < n && k < 32; k++) r[k] = rows[k];
    AcquireSRWLockExclusive(&g_fxLock);
    if (memcmp(r, g_fxRowsNow, sizeof(r)) != 0) { memcpy(g_fxRowsNow, r, sizeof(r)); InterlockedIncrement(&g_fxVer); }
    ReleaseSRWLockExclusive(&g_fxLock);
}
void SetEnabled(bool on) {
    if (Enabled() != on) Logf("shaderfx: in-game shaders %s", on ? "on" : "off");
    InterlockedExchange(&g_enabled, on ? 1 : 0);
}
bool Enabled() { return g_enabled != 0; }
void SetDebug(int mode) {
    if (mode < 0 || mode > 3) mode = 0;
    InterlockedExchange(&g_debug, mode);
    Logf("shaderfx: debug view %d (0 off, 1 marked pixels magenta, 2 rim amount / normals, 3 height)", mode);
}
void SetLightMode(int mode) {
    if (mode < 0 || mode > 2) mode = 0;
    if (mode != g_lightMode)
        Logf("shaderfx: fighter lighting = %s", mode == 2 ? "normal maps + rim glow" : mode ? "normal maps" : "rim glow");
    InterlockedExchange(&g_lightMode, mode);
}
int LightMode() { return int(g_lightMode); }
void SetNormalSmooth(int pct) {
    pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
    if (pct != g_normalSmooth) Logf("shaderfx: normal-map smoothing %d%%", pct);
    InterlockedExchange(&g_normalSmooth, pct);
}
int NormalSmooth() { return int(g_normalSmooth); }
void SetRimStyle(int style) {
    style = style == 0 ? 0 : 1;
    if (style != g_rimStyle) Logf("shaderfx: rim glow style = %s", style ? "bold" : "classic");
    InterlockedExchange(&g_rimStyle, style);
    stagelight::SetBold(style == 1);
}
int RimStyle() { return int(g_rimStyle); }
void SetClipBelow(float ndcY) {
    g_clipNdc = ndcY;
    g_clipTick = GetTickCount64();
}
void SetSpriteZoom(float zoom) {
    g_spriteZoom = zoom < 1.f ? 1.f : zoom;
    g_spriteZoomFrame = g_frameNo;
}
void SetActive(bool on) { InterlockedExchange(&g_active, on ? 1 : 0); }
void SetSession(bool on) {
    if (InterlockedExchange(&g_session, on ? 1 : 0) != (on ? 1 : 0)) Logf("shaderfx: Party Edition session %s", on ? "on" : "off");
}

}  // namespace shaderfx
