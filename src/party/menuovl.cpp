#include "gpuab.h"
#include "menuovl.h"
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include <algorithm>
#include <wincodec.h>
#include "selui.h"
#include "colfont.h"
#include "shaderfx.h"
#include "pacing.h"
#include "monitors.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "gdiplus.lib")

namespace menuovl {
namespace {

void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char b[300];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(b);
}

// Vertex: canvas position (virtual 1920x1080 px until drawn), texture coords (u < 0 = untextured; layer
// < 0 = our own R8 atlas, else a sheet of the collection's font), colour.
struct V { float x, y, u, v, layer; uint32_t argb; };

std::vector<V> g_build;           // game thread
std::vector<V> g_shown;           // guarded by g_lock
SRWLOCK g_lock = SRWLOCK_INIT;
volatile LONG g_visible = 0;
volatile DWORD g_lastEnd = 0;     // stop drawing when the builder stops publishing (screen gone)

// ---- Font atlas (GDI, built once) ---------------------------------------------------------------------
// ASCII 32..126 drawn in white with a Windows UI font into an 8-bit coverage image; per glyph: atlas rect
// and advance, in atlas pixels at kFontPx line height.
constexpr int kAtlasW = 1024, kAtlasH = 512, kFontPx = 56, kPad = 4;
struct Glyph { float u0, v0, u1, v1, w, adv; };
Glyph g_glyph[128];
std::vector<uint8_t> g_atlas;     // kAtlasW * kAtlasH coverage
bool g_fontOk = false, g_spritesOk = false;
INIT_ONCE g_fontOnce = INIT_ONCE_STATIC_INIT;
constexpr int kGlyphMaxY = 292;   // glyph rows above, sprites below

// Sprite cells in the atlas (pixels): pad 192x128, keyboard 192x96, circle 64x64.
struct SprCell { int x, y, w, h; };
constexpr SprCell kSpr[kSprCount] = {
    {0, 300, 192, 128}, {200, 300, 192, 128}, {400, 300, 192, 96}, {600, 300, 192, 96}, {800, 300, 64, 64}};

// Draws the icon masks in white with GDI+ (anti-aliased) onto the atlas DC.
void DrawSprites(HDC dc) {
    using namespace Gdiplus;
    GdiplusStartupInput in;
    ULONG_PTR token = 0;
    if (GdiplusStartup(&token, &in, nullptr) != Ok) return;
    {
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
        SolidBrush white(Color(255, 255, 255, 255));
        auto rr = [](GraphicsPath& p, float x, float y, float w, float h, float r) {
            p.AddArc(x, y, r * 2, r * 2, 180, 90);
            p.AddArc(x + w - r * 2, y, r * 2, r * 2, 270, 90);
            p.AddArc(x + w - r * 2, y + h - r * 2, r * 2, r * 2, 0, 90);
            p.AddArc(x, y + h - r * 2, r * 2, r * 2, 90, 90);
            p.CloseFigure();
        };
        // Pad body: a rounded shell with two grips (Xbox-like silhouette).
        {
            const SprCell& c = kSpr[kSprPadBody];
            float ox = (float)c.x, oy = (float)c.y;
            GraphicsPath p(FillModeWinding);
            rr(p, ox + 18, oy + 14, 156, 66, 32);
            p.AddEllipse(ox + 8.f, oy + 34.f, 64.f, 88.f);
            p.AddEllipse(ox + 120.f, oy + 34.f, 64.f, 88.f);
            g.FillPath(&white, &p);
        }
        // Pad details (drawn darker on top): d-pad cross and two stick rings.
        {
            const SprCell& c = kSpr[kSprPadDetail];
            float ox = (float)c.x, oy = (float)c.y;
            GraphicsPath p(FillModeWinding);
            rr(p, ox + 38, oy + 44, 34, 12, 3);
            rr(p, ox + 49, oy + 33, 12, 34, 3);
            g.FillPath(&white, &p);
            Pen ring(Color(255, 255, 255, 255), 5.f);
            g.DrawEllipse(&ring, ox + 66.f, oy + 70.f, 22.f, 22.f);
            g.DrawEllipse(&ring, ox + 108.f, oy + 70.f, 22.f, 22.f);
        }
        // Keyboard body and keys.
        {
            const SprCell& c = kSpr[kSprKeyBody];
            GraphicsPath p;
            rr(p, (float)c.x + 4, (float)c.y + 8, 184, 80, 12);
            g.FillPath(&white, &p);
            const SprCell& d = kSpr[kSprKeyDetail];
            GraphicsPath k(FillModeWinding);
            for (int r = 0; r < 3; r++)
                for (int i = 0; i < 9; i++)
                    rr(k, (float)d.x + 14 + i * 19 + (r == 1 ? 5 : 0), (float)d.y + 18 + r * 20, 14, 14, 3);
            rr(k, (float)d.x + 50, (float)d.y + 76, 92, 8, 3);   // space bar
            g.FillPath(&white, &k);
        }
        // Circle (face buttons).
        {
            const SprCell& c = kSpr[kSprCircle];
            g.FillEllipse(&white, (float)c.x + 4, (float)c.y + 4, 56.f, 56.f);
        }
    }
    GdiplusShutdown(token);
    g_spritesOk = true;
}

BOOL CALLBACK BuildAtlas(PINIT_ONCE, PVOID, PVOID*) {
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = kAtlasW;
    bi.bmiHeader.biHeight = -kAtlasH;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bmp = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    HFONT font = nullptr;
    const wchar_t* faces[] = {L"Segoe UI Semibold", L"Segoe UI", L"Arial", L"Tahoma"};
    for (const wchar_t* f : faces) {
        font = CreateFontW(-(kFontPx * 3 / 4), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                           CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, f);
        if (font) break;
    }
    if (dc && bmp && bits && font) {
        HGDIOBJ oldB = SelectObject(dc, bmp), oldF = SelectObject(dc, font);
        memset(bits, 0, kAtlasW * kAtlasH * 4);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        int x = kPad, y = kPad;
        bool fit = true;
        for (int c = 32; c < 127; c++) {
            wchar_t ch = (wchar_t)c;
            SIZE sz{};
            GetTextExtentPoint32W(dc, &ch, 1, &sz);
            ABC abc{};
            int w = sz.cx, extra = 0;
            if (GetCharABCWidthsW(dc, ch, ch, &abc)) {   // italic overhangs: room for the black box
                extra = (abc.abcA < 0 ? -abc.abcA : 0) + (abc.abcC < 0 ? -abc.abcC : 0);
            }
            int cellW = w + extra + kPad;
            if (x + cellW > kAtlasW) { x = kPad; y += kFontPx + kPad; }
            if (y + kFontPx > kGlyphMaxY) { fit = false; break; }
            int ox = abc.abcA < 0 ? -abc.abcA : 0;
            TextOutW(dc, x + ox, y, &ch, 1);
            Glyph& g = g_glyph[c];
            g.u0 = (float)x / kAtlasW;
            g.v0 = (float)y / kAtlasH;
            g.u1 = (float)(x + w + extra) / kAtlasW;
            g.v1 = (float)(y + kFontPx) / kAtlasH;
            g.w = (float)(w + extra);
            g.adv = (float)w;
            x += cellW;
        }
        GdiFlush();
        if (fit) DrawSprites(dc);
        GdiFlush();
        if (fit) {
            g_atlas.resize(kAtlasW * kAtlasH);
            const uint8_t* p = static_cast<const uint8_t*>(bits);
            for (int i = 0; i < kAtlasW * kAtlasH; i++) {
                int r = p[i * 4 + 2], gg = p[i * 4 + 1], b = p[i * 4];
                g_atlas[i] = (uint8_t)((r + gg + b) / 3);
            }
            g_fontOk = true;
        }
        SelectObject(dc, oldF);
        SelectObject(dc, oldB);
    }
    if (font) DeleteObject(font);
    if (bmp) DeleteObject(bmp);
    if (dc) DeleteDC(dc);
    Logf("menu overlay: font atlas %s, sprites %s", g_fontOk ? "ready" : "failed (pixel font used)",
         g_spritesOk ? "ready" : "missing (flat shapes used)");
    return TRUE;
}
bool FontReady() {
    InitOnceExecuteOnce(&g_fontOnce, BuildAtlas, nullptr, nullptr);
    return g_fontOk;
}

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
PresentFn g_origPresent = nullptr;
thread_local int g_presentDepth = 0;
bool g_installed = false, g_failed = false;

// D3D resources (render thread), rebuilt when the device changes.
ID3D11Device* g_dev = nullptr;
ID3D11VertexShader* g_vs = nullptr;
ID3D11PixelShader* g_ps = nullptr;
ID3D11InputLayout* g_il = nullptr;
ID3D11Buffer* g_vb = nullptr;
UINT g_vbCap = 0;
ID3D11BlendState* g_blend = nullptr;
ID3D11RasterizerState* g_rs = nullptr;
ID3D11DepthStencilState* g_ds = nullptr;
ID3D11Texture2D* g_tex = nullptr;
ID3D11ShaderResourceView* g_srv = nullptr;
ID3D11SamplerState* g_smp = nullptr;
ID3D11Texture2D* g_ftex = nullptr;           // the collection's font sheets (BC7 array), if loaded
ID3D11ShaderResourceView* g_fsrv = nullptr;
// Pictures (Image / SetImage): kImgSlots RGBA 256x256 slices; the game thread hands in pixels (g_imgPend, under
// g_lock), the draw thread uploads a slot when its generation changed.
constexpr int kImgSlots = 18, kImgSize = 256;   // (slot = player + 6 * hero; the other modes use 0..5)
ID3D11Texture2D* g_img = nullptr;
ID3D11ShaderResourceView* g_imgSrv = nullptr;
std::vector<uint32_t> g_imgPend[kImgSlots];
unsigned g_imgGen[kImgSlots] = {}, g_imgUp[kImgSlots] = {};

template <class T> void Rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

void FreeRes() {
    Rel(g_vs); Rel(g_ps); Rel(g_il); Rel(g_vb); Rel(g_blend); Rel(g_rs); Rel(g_ds);
    Rel(g_srv); Rel(g_tex); Rel(g_smp); Rel(g_fsrv); Rel(g_ftex); Rel(g_imgSrv); Rel(g_img);
    for (unsigned& u : g_imgUp) u = 0;
    g_vbCap = 0;
    g_dev = nullptr;
}

const char kHlsl[] =
    "Texture2D t : register(t0); Texture2DArray f : register(t1); Texture2DArray im : register(t2); SamplerState s : register(s0);\n"
    "struct VI { float2 p : POSITION; float3 uv : TEXCOORD; float4 c : COLOR; };\n"
    "struct VO { float4 p : SV_Position; float3 uv : TEXCOORD; float4 c : COLOR; };\n"
    "VO vs(VI i) { VO o; o.p = float4(i.p, 0, 1); o.uv = i.uv; o.c = i.c; return o; }\n"
    "float4 ps(VO i) : SV_Target {\n"
    "  if (i.uv.z >= 999.5) return im.Sample(s, float3(i.uv.xy, i.uv.z - 1000.0)) * i.c;\n"   // pictures
    "  float a = 1.0;\n"   // the collection's sheets: green glyphs on purple -> coverage = green
    "  if (i.uv.x >= 0) a = i.uv.z < 0 ? t.Sample(s, i.uv.xy).r : f.Sample(s, i.uv).g;\n"
    "  return float4(i.c.rgb, i.c.a * a); }\n";

using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR,
                                   UINT, UINT, ID3DBlob**, ID3DBlob**);

bool MakeRes(ID3D11Device* dev) {
    if (dev == g_dev && g_vs) return true;
    FreeRes();
    static CompileFn compile = nullptr;
    if (!compile) {
        HMODULE m = LoadLibraryW(L"d3dcompiler_47.dll");
        if (m) compile = reinterpret_cast<CompileFn>(GetProcAddress(m, "D3DCompile"));
        if (!compile) { Logf("menu overlay: d3dcompiler_47 missing"); return false; }
    }
    ID3DBlob *vsb = nullptr, *psb = nullptr, *err = nullptr;
    if (FAILED(compile(kHlsl, sizeof(kHlsl) - 1, "menuovl", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vsb, &err)) ||
        FAILED(compile(kHlsl, sizeof(kHlsl) - 1, "menuovl", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &psb, &err))) {
        Logf("menu overlay: shader compile failed %s", err ? (const char*)err->GetBufferPointer() : "");
        Rel(vsb); Rel(psb); Rel(err);
        return false;
    }
    bool ok = SUCCEEDED(dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &g_vs)) &&
              SUCCEEDED(dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &g_ps));
    D3D11_INPUT_ELEMENT_DESC ie[3] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_B8G8R8A8_UNORM, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    ok = ok && SUCCEEDED(dev->CreateInputLayout(ie, 3, vsb->GetBufferPointer(), vsb->GetBufferSize(), &g_il));
    Rel(vsb); Rel(psb); Rel(err);
    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ok = ok && SUCCEEDED(dev->CreateBlendState(&bd, &g_blend));
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    ok = ok && SUCCEEDED(dev->CreateRasterizerState(&rd, &g_rs));
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = FALSE;
    dd.StencilEnable = FALSE;
    ok = ok && SUCCEEDED(dev->CreateDepthStencilState(&dd, &g_ds));
    // Font atlas texture (or a 1x1 white texel when the atlas isn't there, so slot 0 is never empty).
    {
        bool font = FontReady();
        static const uint8_t white = 255;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = font ? kAtlasW : 1;
        td.Height = font ? kAtlasH : 1;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd{font ? (const void*)g_atlas.data() : (const void*)&white, td.Width, 0};
        ok = ok && SUCCEEDED(dev->CreateTexture2D(&td, &sd, &g_tex)) &&
             SUCCEEDED(dev->CreateShaderResourceView(g_tex, nullptr, &g_srv));
        D3D11_SAMPLER_DESC smp{};
        smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        smp.MaxLOD = D3D11_FLOAT32_MAX;
        ok = ok && SUCCEEDED(dev->CreateSamplerState(&smp, &g_smp));
    }
    // The collection's font: its BC7 sheets as one 1024x1024 array (short sheets padded with empty blocks).
    if (ok) {
        if (const colfont::Font* cf = colfont::Get()) {
            UINT n = (UINT)cf->bc7.size();
            std::vector<std::vector<uint8_t>> padded(n);
            std::vector<D3D11_SUBRESOURCE_DATA> init(n);
            for (UINT k = 0; k < n; k++) {
                padded[k].assign(1024 / 4 * 4096, 0);
                memcpy(padded[k].data(), cf->bc7[k].data(), cf->bc7[k].size());
                init[k] = {padded[k].data(), 4096, 0};
            }
            D3D11_TEXTURE2D_DESC fd{};
            fd.Width = 1024;
            fd.Height = 1024;
            fd.MipLevels = 1;
            fd.ArraySize = n;
            fd.Format = DXGI_FORMAT_BC7_UNORM;
            fd.SampleDesc.Count = 1;
            fd.Usage = D3D11_USAGE_IMMUTABLE;
            fd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(dev->CreateTexture2D(&fd, init.data(), &g_ftex)) ||
                FAILED(dev->CreateShaderResourceView(g_ftex, nullptr, &g_fsrv))) {
                Logf("menu overlay: collection font texture failed");
                Rel(g_fsrv); Rel(g_ftex);
            }
        }
    }
    if (ok) {   // picture slots (filled by SetImage)
        D3D11_TEXTURE2D_DESC id{};
        id.Width = id.Height = kImgSize;
        id.MipLevels = 1;
        id.ArraySize = kImgSlots;
        id.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        id.SampleDesc.Count = 1;
        id.Usage = D3D11_USAGE_DEFAULT;
        id.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&id, nullptr, &g_img)) || FAILED(dev->CreateShaderResourceView(g_img, nullptr, &g_imgSrv))) {
            Logf("menu overlay: picture texture failed");
            Rel(g_imgSrv); Rel(g_img);
        }
    }
    if (!ok) { Logf("menu overlay: resource creation failed"); FreeRes(); return false; }
    g_dev = dev;
    Logf("menu overlay: resources ready");
    return true;
}

void Draw(IDXGISwapChain* sc) {
    if (!g_visible || GetTickCount() - g_lastEnd > 500) return;
    std::vector<V> verts;
    AcquireSRWLockShared(&g_lock);
    verts = g_shown;
    ReleaseSRWLockShared(&g_lock);
    if (verts.empty()) return;

    ID3D11Device* dev = nullptr;
    if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) || !dev) return;
    ID3D11DeviceContext* ctx = nullptr;
    dev->GetImmediateContext(&ctx);
    ID3D11Texture2D* bb = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    if (ctx && MakeRes(dev) && SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb))) &&
        SUCCEEDED(dev->CreateRenderTargetView(bb, nullptr, &rtv))) {
        D3D11_TEXTURE2D_DESC td;
        bb->GetDesc(&td);
        // Letterbox the 1920x1080 canvas into the back buffer.
        float W = (float)td.Width, H = (float)td.Height;
        float s = W / 1920.f < H / 1080.f ? W / 1920.f : H / 1080.f;
        float ox = (W - 1920.f * s) / 2, oy = (H - 1080.f * s) / 2;
        for (auto& v : verts) {
            float px = ox + v.x * s, py = oy + v.y * s;
            v.x = px / W * 2.f - 1.f;
            v.y = 1.f - py / H * 2.f;
        }
        UINT bytes = (UINT)(verts.size() * sizeof(V));
        if (bytes > g_vbCap) {
            Rel(g_vb);
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = bytes * 2;
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &g_vb))) g_vbCap = bd.ByteWidth;
        }
        D3D11_MAPPED_SUBRESOURCE ms;
        if (g_vb && SUCCEEDED(ctx->Map(g_vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            memcpy(ms.pData, verts.data(), bytes);
            ctx->Unmap(g_vb, 0);
            if (g_img) {   // pictures handed in since the last upload
                AcquireSRWLockShared(&g_lock);
                for (int k = 0; k < kImgSlots; k++)
                    if (g_imgUp[k] != g_imgGen[k] && g_imgPend[k].size() == size_t(kImgSize) * kImgSize) {
                        ctx->UpdateSubresource(g_img, D3D11CalcSubresource(0, UINT(k), 1), nullptr, g_imgPend[k].data(), kImgSize * 4, 0);
                        g_imgUp[k] = g_imgGen[k];
                    }
                ReleaseSRWLockShared(&g_lock);
            }

            // Save the state we touch.
            ID3D11RenderTargetView* oRtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
            ID3D11DepthStencilView* oDsv = nullptr;
            ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, oRtv, &oDsv);
            UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
            D3D11_VIEWPORT oVp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
            ctx->RSGetViewports(&nvp, oVp);
            ID3D11RasterizerState* oRs = nullptr; ctx->RSGetState(&oRs);
            ID3D11BlendState* oBs = nullptr; float oBf[4]; UINT oMask = 0; ctx->OMGetBlendState(&oBs, oBf, &oMask);
            ID3D11DepthStencilState* oDs = nullptr; UINT oRef = 0; ctx->OMGetDepthStencilState(&oDs, &oRef);
            ID3D11InputLayout* oIl = nullptr; ctx->IAGetInputLayout(&oIl);
            D3D11_PRIMITIVE_TOPOLOGY oTop; ctx->IAGetPrimitiveTopology(&oTop);
            ID3D11Buffer* oVb = nullptr; UINT oStride = 0, oOff = 0; ctx->IAGetVertexBuffers(0, 1, &oVb, &oStride, &oOff);
            ID3D11VertexShader* oVs = nullptr; ctx->VSGetShader(&oVs, nullptr, nullptr);
            ID3D11PixelShader* oPs = nullptr; ctx->PSGetShader(&oPs, nullptr, nullptr);
            ID3D11GeometryShader* oGs = nullptr; ctx->GSGetShader(&oGs, nullptr, nullptr);
            ID3D11HullShader* oHs = nullptr; ctx->HSGetShader(&oHs, nullptr, nullptr);
            ID3D11DomainShader* oDsh = nullptr; ctx->DSGetShader(&oDsh, nullptr, nullptr);
            ID3D11ShaderResourceView* oSrv[3] = {}; ctx->PSGetShaderResources(0, 3, oSrv);
            ID3D11SamplerState* oSmp = nullptr; ctx->PSGetSamplers(0, 1, &oSmp);

            D3D11_VIEWPORT vp{0, 0, W, H, 0, 1};
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            ctx->RSSetViewports(1, &vp);
            ctx->RSSetState(g_rs);
            float bf[4] = {0, 0, 0, 0};
            ctx->OMSetBlendState(g_blend, bf, 0xFFFFFFFF);
            ctx->OMSetDepthStencilState(g_ds, 0);
            ctx->IASetInputLayout(g_il);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            UINT stride = sizeof(V), off = 0;
            ctx->IASetVertexBuffers(0, 1, &g_vb, &stride, &off);
            ctx->VSSetShader(g_vs, nullptr, 0);
            ctx->PSSetShader(g_ps, nullptr, 0);
            ID3D11ShaderResourceView* srvs[3] = {g_srv, g_fsrv, g_imgSrv};
            ctx->PSSetShaderResources(0, 3, srvs);
            ctx->PSSetSamplers(0, 1, &g_smp);
            ctx->GSSetShader(nullptr, nullptr, 0);
            ctx->HSSetShader(nullptr, nullptr, 0);
            ctx->DSSetShader(nullptr, nullptr, 0);
            ctx->Draw((UINT)verts.size(), 0);

            ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, oRtv, oDsv);
            ctx->RSSetViewports(nvp, oVp);
            ctx->RSSetState(oRs);
            ctx->OMSetBlendState(oBs, oBf, oMask);
            ctx->OMSetDepthStencilState(oDs, oRef);
            ctx->IASetInputLayout(oIl);
            ctx->IASetPrimitiveTopology(oTop);
            ctx->IASetVertexBuffers(0, 1, &oVb, &oStride, &oOff);
            ctx->VSSetShader(oVs, nullptr, 0);
            ctx->PSSetShader(oPs, nullptr, 0);
            ctx->GSSetShader(oGs, nullptr, 0);
            ctx->HSSetShader(oHs, nullptr, 0);
            ctx->DSSetShader(oDsh, nullptr, 0);
            ctx->PSSetShaderResources(0, 3, oSrv);
            ctx->PSSetSamplers(0, 1, &oSmp);
            for (auto* r : oRtv) Rel(r);
            Rel(oDsv); Rel(oRs); Rel(oBs); Rel(oDs); Rel(oIl); Rel(oVb); Rel(oVs); Rel(oPs); Rel(oGs); Rel(oHs);
            Rel(oDsh); Rel(oSrv[0]); Rel(oSrv[1]); Rel(oSrv[2]); Rel(oSmp);
        }
    }
    Rel(rtv);
    Rel(bb);
    Rel(ctx);
    dev->Release();
}

// GPU time per frame (TheSplitScreenGuy 2026-12-05: Titan stutters while the CPU-side frame log shows a clean 60): timestamp
// queries from one Present to the next = the time the GPU spent getting from the end of the last frame to the end of
// this one (busy time when the GPU is the bottleneck). Read 4 frames later without waiting; every 10 s: average,
// worst and how many frames went over 16.7 ms, plus each frame over 20 ms on its own line (at most 10 per 10 s).
// The frame starts at its first draw on the immediate context (shaderfx's draw hooks call FirstDraw), so the time
// spent waiting for the screen's refresh after Present isn't counted: the result is the GPU's busy time.
// 2026-12-06: Present-to-Present (even from the first ExecuteCommandList) measured the frame period - 16.67 ms on
// every stage and every A/B phase, because the GPU idles between the game's command lists while the CPU waits.
// Now each ExecuteCommandList is bracketed by its own timestamp pair (shaderfx g_onExec) and a frame's busy time is
// the sum of those; "span" = first list's start to Present (includes idle gaps and the overlay).
// The match is drawn straight on the immediate context (no command lists during a fight), so every draw is bracketed
// (shaderfx draw hooks call g_onExec too). ~1300+ draws per frame: only while [debug] gpuAB runs.
constexpr int kGpuLists = 4096;   // draws / command lists timed per frame (more are counted as untimed)
struct GpuT {
    ID3D11Query* dis = nullptr; ID3D11Query* t[kGpuLists * 2] = {}; ID3D11Query* end = nullptr;
    int k = 0, extra = 0, st = 0;   // k: lists timed; st: 0 free, 1 begun (collecting), 3 waiting to be read
};
GpuT g_gq[3];
constexpr int kGpuSlots = 3;
int g_gqi = 0;
ID3D11DeviceContext* g_imm = nullptr;
void* g_immAlias = nullptr;   // the engine's own pointer to the immediate context (another interface of the same object)
void OnExec(void* c, bool after) {
    GpuT& q = g_gq[g_gqi];
    if (q.st != 1) return;
    if (c != g_imm && c != g_immAlias) {
        if (static_cast<ID3D11DeviceContext*>(c)->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return;
        g_immAlias = c;
    }
    if (q.k >= kGpuLists) { if (after) q.extra++; return; }
    g_imm->End(q.t[q.k * 2 + (after ? 1 : 0)]);
    if (after) q.k++;
}
void GpuTime(IDXGISwapChain* sc) {
    ID3D11Device* dev = nullptr;
    if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) || !dev) return;
    ID3D11DeviceContext* ctx = nullptr;
    dev->GetImmediateContext(&ctx);
    if ((gpuab::g_cpu || gpuab::g_phase < 0 && !gpuab::g_time) && !g_gq[0].dis) { ctx->Release(); dev->Release(); return; }   // per-draw timing: only under [debug] gpuAB
    if (!g_gq[0].dis) {
        D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, qt{D3D11_QUERY_TIMESTAMP, 0};
        for (auto& q : g_gq) {
            dev->CreateQuery(&qd, &q.dis); dev->CreateQuery(&qt, &q.end);
            for (auto*& t : q.t) dev->CreateQuery(&qt, &t);
        }
    }
    static double sum = 0, worst = 0, spanSum = 0, maxDraw = 0;
    static int n = 0, over = 0, logged = 0, lists = 0, untimed = 0;
    static double abSum[gpuab::kPhases] = {};
    static int abN[gpuab::kPhases] = {};
    static ULONGLONG since = GetTickCount64();
    if (g_gq[0].dis && g_gq[0].end && g_gq[0].t[kGpuLists * 2 - 1]) {
        g_imm = ctx;
        shaderfx::g_onExec = &OnExec;
        GpuT& cur = g_gq[g_gqi];
        if (cur.st == 1) { ctx->End(cur.end); ctx->End(cur.dis); cur.st = 3; }   // this frame ends here
        for (auto& q : g_gq) {   // finished frames: read the ones the GPU is done with
            if (q.st != 3) continue;
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
            if (ctx->GetData(q.dis, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
            static UINT64 ts[kGpuLists * 2]; UINT64 e = 0;
            bool ok = ctx->GetData(q.end, &e, sizeof(e), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK;
            for (int i = 0; ok && i < q.k * 2; i++) ok = ctx->GetData(q.t[i], &ts[i], sizeof(UINT64), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK;
            if (!ok) continue;
            q.st = 0;
            if (dj.Disjoint || !dj.Frequency || !q.k) continue;
            const double f = 1000.0 / double(dj.Frequency);
            double ms = 0;
            for (int i = 0; i < q.k; i++) if (ts[i * 2 + 1] > ts[i * 2]) { const double d = double(ts[i * 2 + 1] - ts[i * 2]) * f; ms += d; maxDraw = (std::max)(maxDraw, d); }
            sum += ms; n++; worst = (std::max)(worst, ms); lists += q.k; untimed += q.extra;
            if (e > ts[0]) spanSum += double(e - ts[0]) * f;
            const long ph = gpuab::g_phase;   // [debug] gpuAB: busy time per phase (frames read ~4 later: close enough)
            if (ph >= 0 && ph < gpuab::kPhases) { abSum[ph] += ms; abN[ph]++; }
            if (ms > 16.7) over++;
            if (ms > 20.0 && logged < 10) { logged++; Logf("gpu: slow frame %.1f ms busy", ms); }
        }
        g_gqi = (g_gqi + 1) % kGpuSlots;   // the next frame starts here (skipped if its slot is still waiting)
        GpuT& nx = g_gq[g_gqi];
        if (nx.st == 0) { ctx->Begin(nx.dis); nx.k = nx.extra = 0; nx.st = 1; }
    }
    const ULONGLONG now = GetTickCount64();
    if (now - since >= 10000) {
        if (n) Logf("gpu: %.2f ms busy per frame (avg), worst %.1f ms, %d of %d frames over 16.7 ms | span %.2f ms, %.0f draws per frame, %d untimed, slowest draw %.2f ms",
                    sum / n, worst, over, n, spanSum / n, double(lists) / n, untimed, maxDraw);
        sum = worst = spanSum = maxDraw = 0; n = over = logged = lists = untimed = 0; since = now;
        static int abLogs = 0;
        if (gpuab::g_phase >= 0 && ++abLogs % 6 == 0) {   // the A/B table, once a full cycle has had time to run
            char line[512]; int k = 0;
            for (int p = 0; p < gpuab::kPhases; p++)
                k += sprintf_s(line + k, sizeof(line) - k, "%s%s %.2f ms (%d)", p ? " | " : "", gpuab::Name(p), abN[p] ? abSum[p] / abN[p] : 0.0, abN[p]);
            Logf("gpu A/B: %s", line);
            for (int p = 0; p < gpuab::kPhases; p++) { abSum[p] = 0; abN[p] = 0; }
        }
    }
    ctx->Release();
    dev->Release();
}

// ---- test screenshots (TheSplitScreenGuy 2026-12-06: the test scripts' screen copies pulled the game to the front every few
// seconds, "sometimes i need to message u but it takes focus back to the game"): Shot() asks for the next frame, the
// Present hook copies the back buffer (as shown, overlay included) into g_shotPx as BGRA, Shot() writes the PNG.
volatile LONG g_shotWant = 0;
HANDLE g_shotEvt = nullptr;
std::vector<uint8_t> g_shotPx;   // BGRA rows, written by Capture, read by Shot after the event
UINT g_shotW = 0, g_shotH = 0;
bool g_shotOk = false;

void CaptureIn(IDXGISwapChain* sc) {
    g_shotOk = false;
    ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr;
    ID3D11Texture2D *bb = nullptr, *res = nullptr, *stg = nullptr;
    if (SUCCEEDED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) && dev) {
        dev->GetImmediateContext(&ctx);
        if (ctx && SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb)))) {
            D3D11_TEXTURE2D_DESC td; bb->GetDesc(&td);
            const DXGI_FORMAT f = td.Format;
            const bool rgba = f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_R8G8B8A8_TYPELESS;
            const bool bgra = f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8X8_UNORM ||
                              f == DXGI_FORMAT_B8G8R8A8_TYPELESS || f == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
            const bool r10 = f == DXGI_FORMAT_R10G10B10A2_UNORM;
            ID3D11Texture2D* src = bb;
            if (td.SampleDesc.Count > 1) {   // a multisampled back buffer: resolved first
                D3D11_TEXTURE2D_DESC rd = td; rd.SampleDesc.Count = 1; rd.SampleDesc.Quality = 0; rd.BindFlags = 0; rd.MiscFlags = 0;
                if (SUCCEEDED(dev->CreateTexture2D(&rd, nullptr, &res))) { ctx->ResolveSubresource(res, 0, bb, 0, f); src = res; }
            }
            D3D11_TEXTURE2D_DESC sd = td;
            sd.SampleDesc.Count = 1; sd.SampleDesc.Quality = 0; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; sd.MiscFlags = 0; sd.MipLevels = 1; sd.ArraySize = 1;
            if ((rgba || bgra || r10) && SUCCEEDED(dev->CreateTexture2D(&sd, nullptr, &stg))) {
                ctx->CopyResource(stg, src);
                D3D11_MAPPED_SUBRESOURCE m;
                if (SUCCEEDED(ctx->Map(stg, 0, D3D11_MAP_READ, 0, &m))) {
                    g_shotW = td.Width; g_shotH = td.Height;
                    g_shotPx.resize(size_t(td.Width) * td.Height * 4);
                    for (UINT y = 0; y < td.Height; y++) {
                        const uint8_t* s = static_cast<const uint8_t*>(m.pData) + size_t(y) * m.RowPitch;
                        uint8_t* d = g_shotPx.data() + size_t(y) * td.Width * 4;
                        for (UINT x = 0; x < td.Width; x++, s += 4, d += 4) {
                            if (bgra) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; }
                            else if (rgba) { d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; }
                            else { const uint32_t v = *reinterpret_cast<const uint32_t*>(s);
                                   d[2] = uint8_t((v & 1023) >> 2); d[1] = uint8_t(((v >> 10) & 1023) >> 2); d[0] = uint8_t(((v >> 20) & 1023) >> 2); }
                            d[3] = 255;
                        }
                    }
                    ctx->Unmap(stg, 0);
                    g_shotOk = true;
                }
            }
            if (!g_shotOk) Logf("test shot: back buffer format %d not read", int(f));
        }
    }
    if (stg) stg->Release();
    if (res) res->Release();
    if (bb) bb->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
}
void Capture(IDXGISwapChain* sc) {
    if (InterlockedCompareExchange(&g_shotWant, 0, 1) != 1) return;
    __try { CaptureIn(sc); } __except (EXCEPTION_EXECUTE_HANDLER) { g_shotOk = false; }
    if (g_shotEvt) SetEvent(g_shotEvt);
}

// Once, and again when the window moves to another screen: how the game presents and the refresh rate of the screen it
// is on (TheSplitScreenGuy 2026-12-06: Ashen Crown "stutters throughout" while every Present was on time and a new frame - the
// main screen runs at 144 Hz, and 60 frames on 144 Hz alternate 2 and 3 refreshes each: judder).
void LogPresentSetup(IDXGISwapChain* sc, UINT sync) {
    static wchar_t lastDev[32] = L"";
    static UINT lastSync = 99;
    static ULONGLONG checked = 0;
    if (GetTickCount64() - checked < 5000) return;
    checked = GetTickCount64();
    IDXGIOutput* out = nullptr;
    DXGI_OUTPUT_DESC od{};
    if (FAILED(sc->GetContainingOutput(&out)) || !out) return;
    out->GetDesc(&od);
    out->Release();
    if (!wcscmp(od.DeviceName, lastDev) && sync == lastSync) return;
    wcscpy_s(lastDev, od.DeviceName); lastSync = sync;
    DEVMODEW dm{}; dm.dmSize = sizeof(dm);
    const int hz = EnumDisplaySettingsW(od.DeviceName, ENUM_CURRENT_SETTINGS, &dm) ? int(dm.dmDisplayFrequency) : 0;
    DXGI_SWAP_CHAIN_DESC d{};
    sc->GetDesc(&d);
    char dev[64]; WideCharToMultiByte(CP_UTF8, 0, od.DeviceName, -1, dev, sizeof(dev), nullptr, nullptr);
    Logf("pacing: game on %s at %d Hz%s | swap chain: %s, swap effect %d, %u buffers, present sync interval %u", dev, hz,
         hz && hz % 60 ? " (not a multiple of 60: the game's 60 frames can't show evenly - judder)" : "",
         d.Windowed ? "windowed" : "fullscreen", int(d.SwapEffect), d.BufferCount, sync);
}

HRESULT STDMETHODCALLTYPE HookPresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
    if (monitors::Ours(sc)) return g_origPresent(sc, sync, flags);   // screen 2's own swap chain (same vtable)
    if (g_presentDepth) return g_origPresent(sc, sync, flags);   // a Present made inside ours: pass straight through
    g_presentDepth++;
    if (!(flags & DXGI_PRESENT_TEST)) {
        __try { LogPresentSetup(sc, sync); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        __try { Draw(sc); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        __try { monitors::OnPresent(sc); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        Capture(sc);
        __try { GpuTime(sc); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        shaderfx::OnPresent();   // frame boundary for the D3D11 draw trace
        __try { pacing::OnPresent(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    LARGE_INTEGER p0, p1; QueryPerformanceCounter(&p0);
    const HRESULT hr = g_origPresent(sc, sync, flags);
    QueryPerformanceCounter(&p1);
    if (!(flags & DXGI_PRESENT_TEST)) {
        static LARGE_INTEGER qf0{};
        if (!qf0.QuadPart) QueryPerformanceFrequency(&qf0);
        __try { pacing::AfterPresent(double(p1.QuadPart - p0.QuadPart) * 1000.0 / double(qf0.QuadPart)); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (!(flags & DXGI_PRESENT_TEST) && monitors::SplitOn()) {   // timing (2-monitor frame-rate work): ms inside Present
        static LARGE_INTEGER qf{}; static double sum = 0, mx = 0, gapSum = 0, gapMax = 0; static int n = 0; static LARGE_INTEGER last{};
        if (!qf.QuadPart) QueryPerformanceFrequency(&qf);
        const double in = double(p1.QuadPart - p0.QuadPart) * 1000.0 / double(qf.QuadPart);
        const double gap = last.QuadPart ? double(p0.QuadPart - last.QuadPart) * 1000.0 / double(qf.QuadPart) : 0;
        last = p1;
        sum += in; if (in > mx) mx = in; gapSum += gap; if (gap > gapMax) gapMax = gap;
        if (++n == 600) {
            Logf("pacing: 2 monitors - ms inside Present avg %.2f max %.1f | render thread outside Present avg %.2f max %.1f (600 frames)",
                 sum / n, mx, gapSum / n, gapMax);
            n = 0; sum = mx = gapSum = gapMax = 0;
        }
    }
    g_presentDepth--;
    if (!(flags & DXGI_PRESENT_TEST)) { __try { monitors::AfterPresent(); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    return hr;
}

LRESULT CALLBACK DummyProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

void Push(float x, float y, uint32_t c, float u = -1.f, float v = -1.f, float layer = -1.f) {
    g_build.push_back({x, y, u, v, layer, c});
}

// The collection's font is used when it loaded and its texture exists on the render side (g_fsrv is
// created there; the game thread only checks the font data, the shader falls back to nothing otherwise).
const colfont::Font* ColFont() { return colfont::Get(); }
// Native font px -> our line box: the collection's caps (~39 px of a 79.25 px line) fill about the same
// part of the box as the Windows font did; kColShift moves the glyphs up to match the old baseline.
constexpr float kColScale = 1.f / 72.f, kColShift = 9.f;

}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }

bool Shot(const std::wstring& path, double scale, std::string* err) {
    static SRWLOCK one = SRWLOCK_INIT;   // one request at a time
    AcquireSRWLockExclusive(&one);
    struct Rel { SRWLOCK* l; ~Rel() { ReleaseSRWLockExclusive(l); } } rel{&one};
    if (!g_installed) { *err = "Present not hooked"; return false; }
    if (!g_shotEvt) g_shotEvt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ResetEvent(g_shotEvt);
    InterlockedExchange(&g_shotWant, 1);
    if (WaitForSingleObject(g_shotEvt, 3000) != WAIT_OBJECT_0) { InterlockedExchange(&g_shotWant, 0); *err = "no frame drawn in 3 s"; return false; }
    if (!g_shotOk) { *err = "back buffer not readable"; return false; }
    if (scale < 0.05 || scale > 1.0) scale = 1.0;
    UINT ow = UINT(g_shotW * scale + 0.5), oh = UINT(g_shotH * scale + 0.5);
    if (ow < 1) ow = 1;
    if (oh < 1) oh = 1;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* fac = nullptr; IWICBitmap* bmp = nullptr; IWICBitmapScaler* sc = nullptr;
    IWICStream* st = nullptr; IWICBitmapEncoder* enc = nullptr; IWICBitmapFrameEncode* fr = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac));
    if (SUCCEEDED(hr)) hr = fac->CreateBitmapFromMemory(g_shotW, g_shotH, GUID_WICPixelFormat32bppBGRA, g_shotW * 4, UINT(g_shotPx.size()), g_shotPx.data(), &bmp);
    if (SUCCEEDED(hr)) hr = fac->CreateBitmapScaler(&sc);
    if (SUCCEEDED(hr)) hr = sc->Initialize(bmp, ow, oh, WICBitmapInterpolationModeFant);
    if (SUCCEEDED(hr)) hr = fac->CreateStream(&st);
    if (SUCCEEDED(hr)) hr = st->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = fac->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc);
    if (SUCCEEDED(hr)) hr = enc->Initialize(st, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = enc->CreateNewFrame(&fr, nullptr);
    if (SUCCEEDED(hr)) hr = fr->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = fr->SetSize(ow, oh);
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr)) hr = fr->SetPixelFormat(&pf);
    if (SUCCEEDED(hr)) hr = fr->WriteSource(sc, nullptr);
    if (SUCCEEDED(hr)) hr = fr->Commit();
    if (SUCCEEDED(hr)) hr = enc->Commit();
    if (fr) fr->Release(); if (enc) enc->Release(); if (st) st->Release(); if (sc) sc->Release(); if (bmp) bmp->Release(); if (fac) fac->Release();
    if (SUCCEEDED(co)) CoUninitialize();
    if (FAILED(hr)) { char b[64]; sprintf_s(b, "png write failed 0x%08lX", hr); *err = b; return false; }
    *err = std::to_string(ow) + "x" + std::to_string(oh);
    return true;
}

bool Install() {
    if (g_installed || g_failed) return true;
    WNDCLASSW wc{};
    wc.lpfnWndProc = DummyProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MvC2PartyOvlDummy";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return false;
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.Width = 64;
    sd.BufferDesc.Height = 64;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                               D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &ctx);
    if (SUCCEEDED(hr) && sc) {
        void** vt = *reinterpret_cast<void***>(sc);
        DWORD old = 0;
        if (VirtualProtect(&vt[8], sizeof(void*), PAGE_READWRITE, &old)) {
            g_origPresent = reinterpret_cast<PresentFn>(vt[8]);
            InterlockedExchangePointer(&vt[8], reinterpret_cast<PVOID>(&HookPresent));
            VirtualProtect(&vt[8], sizeof(void*), old, &old);
            g_installed = true;
            Logf("menu overlay: Present hooked (vtable %p)", vt);
        } else {
            g_failed = true;
        }
    } else {
        Logf("menu overlay: dummy swap chain failed 0x%08lX", hr);
        g_failed = true;
    }
    if (ctx) ctx->Release();
    if (sc) sc->Release();
    if (dev) dev->Release();
    DestroyWindow(hwnd);
    FontReady();       // build the font atlas now, off the game thread
    colfont::Get();    // and read the collection's font from msg.arc
    return true;
}

void Begin() { g_build.clear(); }

void Rect(float x0, float y0, float x1, float y1, uint32_t c) { RectH(x0, y0, x1, y1, c, c); }

void RectH(float x0, float y0, float x1, float y1, uint32_t l, uint32_t r) {
    Push(x0, y0, l); Push(x1, y0, r); Push(x0, y1, l);
    Push(x1, y0, r); Push(x1, y1, r); Push(x0, y1, l);
}

void RectV(float x0, float y0, float x1, float y1, uint32_t t, uint32_t b) {
    Push(x0, y0, t); Push(x1, y0, t); Push(x0, y1, b);
    Push(x1, y0, t); Push(x1, y1, b); Push(x0, y1, b);
}

void Frame(float x0, float y0, float x1, float y1, float t, uint32_t c) {
    Rect(x0, y0, x1, y0 + t, c);
    Rect(x0, y1 - t, x1, y1, c);
    Rect(x0, y0 + t, x0 + t, y1 - t, c);
    Rect(x1 - t, y0 + t, x1, y1 - t, c);
}

void Tri(float ax, float ay, float bx, float by, float cx, float cy, uint32_t c) {
    Push(ax, ay, c); Push(bx, by, c); Push(cx, cy, c);
}

void TriC(float ax, float ay, uint32_t ca, float bx, float by, uint32_t cb, float cx, float cy, uint32_t cc) {
    Push(ax, ay, ca); Push(bx, by, cb); Push(cx, cy, cc);
}

void Quad(const float* p, uint32_t c) {
    Tri(p[0], p[1], p[2], p[3], p[4], p[5], c);
    Tri(p[0], p[1], p[4], p[5], p[6], p[7], c);
}

float TextWidth(const char* s, float px) {
    int n = (int)strlen(s);
    return n ? (n * 6 - 1) * px : 0.f;
}

float Text(float x, float y, const char* s, float px, uint32_t c, int align) {
    float w = TextWidth(s, px);
    if (align == 1) x -= w / 2;
    else if (align == 2) x -= w;
    for (int i = 0; s[i]; i++, x += 6 * px) {
        char ch = s[i];
        if (ch >= 'a' && ch <= 'z') ch = (char)toupper(ch);   // the font has capitals only
        const char* const* rows = selui::GlyphRows(ch);
        if (!rows) continue;
        for (int r = 0; r < 7; r++)
            for (int k = 0; k < 5;) {
                if (rows[r][k] != 'X') { k++; continue; }
                int e = k;
                while (e < 5 && rows[r][e] == 'X') e++;
                Rect(x + k * px, y + r * px, x + e * px, y + (r + 1) * px, c);
                k = e;
            }
    }
    return w;
}

void StyledText(float x, float y, const char* s, float px, uint32_t top, uint32_t bottom, uint32_t edge, uint32_t depth, int align) {
    constexpr float kSlant = 0.32f;   // x per row up
    if (align) x -= (TextWidth(s, px) + 6.f * px * kSlant) * (align == 1 ? 0.5f : 1.f);
    auto mix = [&](float t) {
        uint32_t o = 0xFF000000;
        for (int c = 0; c < 24; c += 8) {
            const float a = float((top >> c) & 255), b = float((bottom >> c) & 255);
            o |= uint32_t(a + (b - a) * t + 0.5f) << c;
        }
        return o;
    };
    auto pass = [&](float dx, float dy, bool face, uint32_t flat) {
        float ox = x + dx;
        for (int i = 0; s[i]; i++, ox += 6 * px) {
            char ch = s[i];
            if (ch >= 'a' && ch <= 'z') ch = (char)toupper(ch);
            const char* const* rows = selui::GlyphRows(ch);
            if (!rows) continue;
            for (int r = 0; r < 7; r++)
                for (int k = 0; k < 5;) {
                    if (rows[r][k] != 'X') { k++; continue; }
                    int e = k;
                    while (e < 5 && rows[r][e] == 'X') e++;
                    const float sh = (6 - r) * px * kSlant, yy = y + dy + r * px;
                    RectV(ox + sh + k * px, yy, ox + sh + e * px, yy + px, face ? mix(r / 7.f) : flat, face ? mix((r + 1) / 7.f) : flat);
                    k = e;
                }
        }
    };
    const float e = px * 0.45f;
    for (int k = 6; k >= 1; k--) pass(k * px * 0.18f + e, k * px * 0.18f + e, false, depth);
    for (int a = 0; a < 9; a++) if (a != 4) pass(e * float(a % 3 - 1), e * float(a / 3 - 1), false, edge);
    pass(0.f, 0.f, true, 0);
}

float FontWidth(const char* s, float size) {
    if (const colfont::Font* cf = ColFont()) {
        float k = size * kColScale, w = 0;
        for (const char* p = s; *p; p++) {
            unsigned char ch = (unsigned char)*p;
            if (ch < 128 && cf->glyph[ch].ok) w += cf->glyph[ch].adv * k;
        }
        return w;
    }
    if (!FontReady()) return TextWidth(s, size / 9.f);
    float k = size / kFontPx, w = 0;
    for (const char* p = s; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch >= 32 && ch < 127) w += g_glyph[ch].adv * k;
    }
    return w;
}

float FontText(float x, float y, const char* s, float size, uint32_t c, int align, bool shadow) {
    if (const colfont::Font* cf = ColFont()) {
        float w = FontWidth(s, size);
        if (align == 1) x -= w / 2;
        else if (align == 2) x -= w;
        float k = size * kColScale;
        auto run = [&](float ox, float oy, uint32_t col) {
            float cx = x + ox;
            for (const char* p = s; *p; p++) {
                unsigned char ch = (unsigned char)*p;
                if (ch >= 128 || !cf->glyph[ch].ok) continue;
                const colfont::Glyph& g = cf->glyph[ch];
                if (ch != ' ' && g.w > 0 && g.h > 0) {
                    float x0 = cx + g.xo * k, y0 = y + oy + (g.yo - kColShift) * k;
                    float x1 = x0 + g.w * k, y1 = y0 + g.h * k;
                    float u0 = g.x / 1024.f, v0 = g.y / 1024.f, u1 = (g.x + g.w) / 1024.f, v1 = (g.y + g.h) / 1024.f;
                    float L = (float)g.sheet;
                    Push(x0, y0, col, u0, v0, L); Push(x1, y0, col, u1, v0, L); Push(x0, y1, col, u0, v1, L);
                    Push(x1, y0, col, u1, v0, L); Push(x1, y1, col, u1, v1, L); Push(x0, y1, col, u0, v1, L);
                }
                cx += g.adv * k;
            }
        };
        if (shadow) {
            uint32_t sh = (((c >> 24) * 0xB0 / 0xFF) << 24) | 0x000A0A14;
            float o = size * 0.06f;
            run(o, o, sh);
            run(-o * 0.5f, o * 0.5f, sh & 0x80FFFFFF);
        }
        run(0, 0, c);
        return w;
    }
    if (!FontReady()) {   // pixel font fallback, vertically centred in the line box
        float px = size / 9.f;
        return Text(align == 1 ? x : align == 2 ? x : x, y + px, s, px, c, align);
    }
    float w = FontWidth(s, size);
    if (align == 1) x -= w / 2;
    else if (align == 2) x -= w;
    float k = size / kFontPx;
    auto run = [&](float ox, float oy, uint32_t col) {
        float cx = x + ox;
        for (const char* p = s; *p; p++) {
            unsigned char ch = (unsigned char)*p;
            if (ch < 32 || ch >= 127) continue;
            const Glyph& g = g_glyph[ch];
            if (ch != ' ') {
                float x0 = cx, y0 = y + oy, x1 = cx + g.w * k, y1 = y + oy + size;
                Push(x0, y0, col, g.u0, g.v0); Push(x1, y0, col, g.u1, g.v0); Push(x0, y1, col, g.u0, g.v1);
                Push(x1, y0, col, g.u1, g.v0); Push(x1, y1, col, g.u1, g.v1); Push(x0, y1, col, g.u0, g.v1);
            }
            cx += g.adv * k;
        }
    };
    if (shadow) {
        uint32_t sh = (((c >> 24) * 0xB0 / 0xFF) << 24) | 0x000A0A14;
        float o = size * 0.06f;
        run(o, o, sh);
        run(-o * 0.5f, o * 0.5f, sh & 0x80FFFFFF);
    }
    run(0, 0, c);
    return w;
}

float SpriteAspect(int id) {
    if (id < 0 || id >= kSprCount) return 1.f;
    return (float)kSpr[id].w / kSpr[id].h;
}

void Sprite(int id, float x0, float y0, float x1, float y1, uint32_t c) {
    if (id < 0 || id >= kSprCount) return;
    if (!FontReady() || !g_spritesOk) {   // flat fallback
        if (id == kSprPadBody || id == kSprKeyBody || id == kSprCircle) Rect(x0, y0, x1, y1, c);
        return;
    }
    const SprCell& s = kSpr[id];
    float u0 = (float)s.x / kAtlasW, v0 = (float)s.y / kAtlasH;
    float u1 = (float)(s.x + s.w) / kAtlasW, v1 = (float)(s.y + s.h) / kAtlasH;
    Push(x0, y0, c, u0, v0); Push(x1, y0, c, u1, v0); Push(x0, y1, c, u0, v1);
    Push(x1, y0, c, u1, v0); Push(x1, y1, c, u1, v1); Push(x0, y1, c, u0, v1);
}

void SetImage(int slot, const uint32_t* rgba) {
    if (slot < 0 || slot >= kImgSlots) return;
    AcquireSRWLockExclusive(&g_lock);
    if (rgba) g_imgPend[slot].assign(rgba, rgba + kImgSize * kImgSize);
    else g_imgPend[slot].assign(size_t(kImgSize) * kImgSize, 0u);
    g_imgGen[slot]++;
    ReleaseSRWLockExclusive(&g_lock);
}

void Image(int slot, float x0, float y0, float x1, float y1, uint32_t c, float u0, float v0, float u1, float v1) {
    if (slot < 0 || slot >= kImgSlots) return;
    const float L = 1000.f + slot;
    Push(x0, y0, c, u0, v0, L); Push(x1, y0, c, u1, v0, L); Push(x0, y1, c, u0, v1, L);
    Push(x1, y0, c, u1, v0, L); Push(x1, y1, c, u1, v1, L); Push(x0, y1, c, u0, v1, L);
}

void ImageQ(int slot, const float* xy8, const float* uv8, uint32_t c) {
    if (slot < 0 || slot >= kImgSlots) return;
    struct P { float x, y, t[2]; };
    P a[12], b[12];
    int n = 4;
    for (int k = 0; k < 4; k++) a[k] = {xy8[2 * k], xy8[2 * k + 1], {uv8[2 * k], uv8[2 * k + 1]}};
    for (int side = 0; side < 4 && n; side++) {   // cut at u = 0, u = 1, v = 0, v = 1
        const int axis = side / 2;
        auto in = [&](const P& p) { return side % 2 ? 1.f - p.t[axis] : p.t[axis]; };
        int m = 0;
        for (int k = 0; k < n; k++) {
            const P &p = a[k], &q = a[(k + 1) % n];
            const float dp = in(p), dq = in(q);
            if (dp >= 0) b[m++] = p;
            if ((dp >= 0) != (dq >= 0)) {
                const float f = dp / (dp - dq);
                b[m++] = {p.x + (q.x - p.x) * f, p.y + (q.y - p.y) * f, {p.t[0] + (q.t[0] - p.t[0]) * f, p.t[1] + (q.t[1] - p.t[1]) * f}};
            }
        }
        n = m;
        for (int k = 0; k < n; k++) a[k] = b[k];
    }
    const float L = 1000.f + slot;
    for (int k = 1; k + 1 < n; k++) for (const P* p : {&a[0], &a[k], &a[k + 1]}) Push(p->x, p->y, c, p->t[0], p->t[1], L);
}

void End() {
    AcquireSRWLockExclusive(&g_lock);
    g_shown = g_build;
    ReleaseSRWLockExclusive(&g_lock);
    g_lastEnd = GetTickCount();
    InterlockedExchange(&g_visible, 1);
}

void Hide() {
    InterlockedExchange(&g_visible, 0);
    AcquireSRWLockExclusive(&g_lock);
    g_shown.clear();
    ReleaseSRWLockExclusive(&g_lock);
}

}  // namespace menuovl
