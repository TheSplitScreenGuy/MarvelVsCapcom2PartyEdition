// Simultaneous on 2 monitors - see monitors.h.
//
// Screen 2 is our own window on the other monitor, drawn with GDI by its own thread. No D3D swap chain: with a
// second swap chain anywhere in the process, the Steam overlay's Present hook recursed until the game's draw thread
// overflowed its stack (crash dumps 2026-12-15: ~25,000 frames of gameoverlayrenderer64 on the game's Present). So
// the game's render thread copies each picture into a small ring of staging textures and reads back the one that
// finished two frames ago (no GPU stall); the screen-2 thread scales those pixels onto its window.
#include "monitors.h"
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wincodec.h>
#include <dwmapi.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "simul.h"
#include "shaderfx.h"

namespace monitors {
namespace {
void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char b[400];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(b);
}
template <class T> void Rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

constexpr int kMax = 3;
constexpr int kRing = 3;
bool g_enabled = true;
volatile LONG g_layout2 = 0;       // two matches on our screen: 0 side by side, 1 stacked

DXGI_FORMAT Typed(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_B8G8R8X8_UNORM;
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return DXGI_FORMAT_B8G8R8A8_UNORM;
    default: return f;
    }
}
bool Rgba(DXGI_FORMAT f) { f = Typed(f); return f == DXGI_FORMAT_R8G8B8A8_UNORM; }
bool Bgra(DXGI_FORMAT f) { f = Typed(f); return f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8X8_UNORM; }
std::wstring GameDir() {
    wchar_t b[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, b, MAX_PATH);
    std::wstring s(b, n);
    size_t k = s.find_last_of(L"\\/");
    return k == std::wstring::npos ? s : s.substr(0, k);
}

// ---- shared state ------------------------------------------------------------------------------------------------
HWND g_wnd = nullptr;
volatile LONG g_wndReady = 0;      // 0 no thread, 2 starting, 1 window made, -1 failed
RECT g_monRect{};                  // the other monitor (desktop coordinates)
volatile LONG g_wantShow = 0;      // game thread's wish
volatile LONG g_shown = 0;         // window shown (screen-2 thread's state)
HWND g_gameWnd = nullptr;          // from the game's swap chain
volatile LONG g_splitOn = 0;       // game thread: split per monitor this frame
volatile LONG g_matches = 2;
volatile LONG g_mirror = 0;        // game ended: show the main screen
volatile LONG g_state = 0;
volatile LONG g_failed = 0;
volatile LONG g_lastUpdate = 0;
constexpr UINT kMsgShow = WM_APP + 1;

// A picture handed from the game's render thread to the screen-2 thread: BGRA pixels, top-down.
struct Frame {
    SRWLOCK lock = SRWLOCK_INIT;
    std::vector<uint8_t> px;
    UINT w = 0, h = 0;
    volatile LONG at = 0;              // GetTickCount of the last frame
    volatile LONG count = 0;           // frames handed over (rate log)
    volatile LONG dark = 0, same = 0, repeat = 0;   // diagnostics (rate log): nearly black / equal to another match / unchanged
    uint32_t hash = 0;
};
// The game-device side of one picture: staging ring.
struct Reader {
    ID3D11Texture2D* st[kRing] = {};
    UINT w = 0, h = 0;
    DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN;
    int next = 0;                      // ring slot the next copy goes to
    int filled = 0;                    // copies made since (re)creation
};
Frame g_frame[kMax];                   // [1], [2]: matches 2 and 3
Frame g_mirrorFrame;
Reader g_reader[kMax];
Reader g_mirrorReader;
ID3D11Device* g_gdev = nullptr;
ID3D11Texture2D* g_resolve = nullptr;
ID3D11Texture2D* g_target = nullptr;   // the game's render target, noted while it is bound (draw thread)
// The D3D context the game records its draws on, found in the game's own context object (draw hook's ctx). When it is
// a deferred context, the draws only run when its command list is executed later, so a copy on the immediate context
// right after a match "draw" reads an older picture (2026-12-16: screen 2 showed match 1 twice). Copies then go on
// this context, in order with the draws.
ID3D11DeviceContext* g_drawCtx = nullptr;
uintptr_t g_drawCtxObj = 0;            // game context object scanned (0 = not yet)
DWORD g_presentThread = 0, g_copyThread = 0;

void FreeReader(Reader& r) { for (auto*& t : r.st) Rel(t); r.w = r.h = 0; r.next = r.filled = 0; }
void FreeReaders() { for (Reader& r : g_reader) FreeReader(r); FreeReader(g_mirrorReader); Rel(g_resolve); Rel(g_target); Rel(g_drawCtx); g_drawCtxObj = 0; }
ID3D11Texture2D* BoundTarget(ID3D11DeviceContext* ctx) {
    ID3D11RenderTargetView* rtv = nullptr;
    ctx->OMGetRenderTargets(1, &rtv, nullptr);
    ID3D11Resource* res = nullptr;
    ID3D11Texture2D* rt = nullptr;
    if (rtv) { rtv->GetResource(&res); Rel(rtv); }
    if (res) { res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&rt)); Rel(res); }
    return rt;
}

bool MakeReader(Reader& r, UINT w, UINT h, DXGI_FORMAT f) {
    if (r.st[0] && r.w == w && r.h == h && r.f == f) return true;
    FreeReader(r);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = f; d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (auto*& t : r.st)
        if (FAILED(g_gdev->CreateTexture2D(&d, nullptr, &t))) { FreeReader(r); return false; }
    r.w = w; r.h = h; r.f = f;
    return true;
}

// Copies a box of a game texture into the ring and reads back the oldest finished copy into the frame.
// rec: the context the copy is recorded on (in order with the game's draws); ctx: the immediate context (Map).
void CopyInto(Reader& r, Frame& fr, ID3D11DeviceContext* ctx, ID3D11Texture2D* rt, const D3D11_BOX* box,
              ID3D11DeviceContext* rec = nullptr) {
    if (!rec) rec = ctx;
    D3D11_TEXTURE2D_DESC d;
    rt->GetDesc(&d);
    if (!Rgba(d.Format) && !Bgra(d.Format)) {
        static bool said = false;
        if (!said) { said = true; Logf("monitors: picture format %d not supported - screen 2 can't copy", int(d.Format)); }
        return;
    }
    const UINT w = box ? box->right - box->left : d.Width, h = box ? box->bottom - box->top : d.Height;
    if (!w || !h || !MakeReader(r, w, h, Typed(d.Format))) return;
    ID3D11Texture2D* src = rt;
    if (d.SampleDesc.Count > 1) {
        D3D11_TEXTURE2D_DESC rd = d;
        rd.SampleDesc.Count = 1; rd.SampleDesc.Quality = 0; rd.BindFlags = 0; rd.MiscFlags = 0; rd.Usage = D3D11_USAGE_DEFAULT;
        D3D11_TEXTURE2D_DESC have{};
        if (g_resolve) g_resolve->GetDesc(&have);
        if (!g_resolve || have.Width != d.Width || have.Height != d.Height || have.Format != d.Format) {
            Rel(g_resolve);
            g_gdev->CreateTexture2D(&rd, nullptr, &g_resolve);
        }
        if (!g_resolve) return;
        rec->ResolveSubresource(g_resolve, 0, rt, 0, Typed(d.Format));
        src = g_resolve;
    }
    rec->CopySubresourceRegion(r.st[r.next], 0, 0, 0, 0, src, 0, box);
    r.next = (r.next + 1) % kRing;
    if (r.filled < kRing) { r.filled++; if (r.filled < kRing) return; }
    // r.next is now the oldest copy (two frames back): read it if the GPU is done with it.
    ID3D11Texture2D* old = r.st[r.next];
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(old, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) return;
    if (TryAcquireSRWLockExclusive(&fr.lock)) {   // the screen-2 thread is drawing: skip this one
        const bool swap = Rgba(r.f);
        fr.px.resize(size_t(w) * h * 4);
        for (UINT y = 0; y < h; y++) {
            const uint8_t* s = static_cast<const uint8_t*>(m.pData) + size_t(y) * m.RowPitch;
            uint8_t* o = &fr.px[size_t(y) * w * 4];
            if (!swap) { memcpy(o, s, size_t(w) * 4); continue; }
            const uint32_t* s4 = reinterpret_cast<const uint32_t*>(s);
            uint32_t* o4 = reinterpret_cast<uint32_t*>(o);
            for (UINT x = 0; x < w; x++) {
                const uint32_t v = s4[x];
                o4[x] = (v & 0xFF00FF00u) | ((v & 0xFFu) << 16) | ((v >> 16) & 0xFFu);
            }
        }
        fr.w = w; fr.h = h;
        {   // diagnostics: a sample of the picture (flicker hunt, 2026-12-16)
            uint32_t hsh = 2166136261u; uint64_t sum = 0; int n = 0;
            for (UINT y = 4; y < h; y += 37)
                for (UINT x = 4; x < w; x += 41) {
                    const uint32_t v = *reinterpret_cast<const uint32_t*>(&fr.px[(size_t(y) * w + x) * 4]);
                    hsh = (hsh ^ v) * 16777619u; sum += (v & 0xFF) + ((v >> 8) & 0xFF) + ((v >> 16) & 0xFF); n++;
                }
            if (n && sum / n < 24) InterlockedIncrement(&fr.dark);
            if (hsh == fr.hash) InterlockedIncrement(&fr.repeat);
            for (const Frame& o : g_frame) if (&o != &fr && o.hash == hsh) InterlockedIncrement(&fr.same);
            fr.hash = hsh;
        }
        ReleaseSRWLockExclusive(&fr.lock);
        InterlockedExchange(&fr.at, LONG(GetTickCount()));
        InterlockedIncrement(&fr.count);
    }
    ctx->Unmap(old, 0);
}

// ---- screen-2 thread (GDI) -----------------------------------------------------------------------------------------
struct Image { std::vector<uint8_t> px; UINT w = 0, h = 0; };
Image g_ph[2];                     // placeholders: [0] 2 matches, [1] 3 matches
bool g_phTried = false;
HDC g_mem = nullptr;               // the composed screen (DIB section)
HBITMAP g_bmp = nullptr;
void* g_bits = nullptr;
int g_bw = 0, g_bh = 0;

bool LoadPng(const std::wstring& path, Image& img) {
    IWICImagingFactory* f = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICFormatConverter* cv = nullptr;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
        SUCCEEDED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(f->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
        UINT w = 0, h = 0;
        cv->GetSize(&w, &h);
        if (w && h && w <= 8192 && h <= 8192) {
            img.px.resize(size_t(w) * h * 4);
            ok = SUCCEEDED(cv->CopyPixels(nullptr, w * 4, UINT(img.px.size()), img.px.data()));
            if (ok) { img.w = w; img.h = h; }
        }
    }
    Rel(cv); Rel(fr); Rel(dec); Rel(f);
    return ok;
}

bool EnsureCanvas() {
    const int w = int(g_monRect.right - g_monRect.left), h = int(g_monRect.bottom - g_monRect.top);
    if (g_mem && g_bw == w && g_bh == h) return true;
    if (g_mem) { DeleteDC(g_mem); g_mem = nullptr; }
    if (g_bmp) { DeleteObject(g_bmp); g_bmp = nullptr; }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    g_bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &g_bits, nullptr, 0);
    if (!g_bmp) return false;
    g_mem = CreateCompatibleDC(nullptr);
    SelectObject(g_mem, g_bmp);
    SetStretchBltMode(g_mem, HALFTONE);
    SetBrushOrgEx(g_mem, 0, 0, nullptr);
    g_bw = w; g_bh = h;
    Logf("monitors: screen 2 canvas %dx%d", w, h);
    return true;
}

struct Box { int x, y, w, h; };
Box Fit(int bx, int by, int bw, int bh, UINT iw, UINT ih) {
    int w = bw, h = int(double(bw) * ih / iw);
    if (h > bh) { h = bh; w = int(double(bh) * iw / ih); }
    return Box{bx + (bw - w) / 2, by + (bh - h) / 2, w, h};
}
void Blit(const uint8_t* px, UINT iw, UINT ih, const Box& b) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = LONG(iw); bi.bmiHeader.biHeight = -LONG(ih);
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    StretchDIBits(g_mem, b.x, b.y, b.w, b.h, 0, 0, iw, ih, px, &bi, DIB_RGB_COLORS, SRCCOPY);
}
std::vector<uint8_t> g_copy;   // screen-2 thread: a frame copied out of the lock (the game thread only try-locks)
bool DrawFrame(Frame& fr, const Box& area, bool dim) {
    bool drew = false;
    UINT w = 0, h = 0;
    AcquireSRWLockShared(&fr.lock);
    if (fr.w && fr.h && fr.px.size() >= size_t(fr.w) * fr.h * 4) {
        w = fr.w; h = fr.h;
        g_copy.assign(fr.px.begin(), fr.px.begin() + size_t(w) * h * 4);
    }
    ReleaseSRWLockShared(&fr.lock);
    if (w && h) {
        const Box b = Fit(area.x, area.y, area.w, area.h, w, h);
        Blit(g_copy.data(), w, h, b);
        drew = true;
        if (dim) {   // a match that stopped drawing (e.g. it ended): darken it
            BLENDFUNCTION bf{AC_SRC_OVER, 0, 160, 0};
            HDC black = CreateCompatibleDC(g_mem);
            HBITMAP one = CreateCompatibleBitmap(g_mem, 1, 1);
            HGDIOBJ o = SelectObject(black, one);
            AlphaBlend(g_mem, b.x, b.y, b.w, b.h, black, 0, 0, 1, 1, bf);
            SelectObject(black, o); DeleteObject(one); DeleteDC(black);
        }
    }
    return drew;
}

bool SavePng(const std::wstring& path, std::vector<uint8_t>& px, UINT w, UINT h);
void SaveShot(const std::wstring& path) {
    const UINT w = UINT(g_bw) / 2, h = UINT(g_bh) / 2;
    std::vector<uint8_t> px(size_t(w) * h * 4);
    const uint8_t* src = static_cast<const uint8_t*>(g_bits);
    for (UINT y = 0; y < h; y++)
        for (UINT x = 0; x < w; x++) {
            memcpy(&px[(size_t(y) * w + x) * 4], src + (size_t(y) * 2 * g_bw + size_t(x) * 2) * 4, 4);
            px[(size_t(y) * w + x) * 4 + 3] = 255;
        }
    if (SavePng(path, px, w, h)) Logf("monitors: screen 2 shot saved (%ux%u)", w, h);
}
// BGRA pixels (alpha forced opaque) to a PNG file.
bool SavePng(const std::wstring& path, std::vector<uint8_t>& px, UINT w, UINT h) {
    for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
    bool ok = false;
    IWICImagingFactory* fac = nullptr; IWICStream* s = nullptr; IWICBitmapEncoder* e = nullptr;
    IWICBitmapFrameEncode* fe = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac))) &&
        SUCCEEDED(fac->CreateStream(&s)) && SUCCEEDED(s->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(fac->CreateEncoder(GUID_ContainerFormatPng, nullptr, &e)) &&
        SUCCEEDED(e->Initialize(s, WICBitmapEncoderNoCache)) && SUCCEEDED(e->CreateNewFrame(&fe, nullptr)) &&
        SUCCEEDED(fe->Initialize(nullptr)) && SUCCEEDED(fe->SetSize(w, h))) {
        WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
        fe->SetPixelFormat(&pf);
        fe->WritePixels(h, w * 4, UINT(px.size()), px.data());
        fe->Commit();
        ok = SUCCEEDED(e->Commit());
    }
    Rel(fe); Rel(e); Rel(s); Rel(fac);
    return ok;
}
// Test screenshot of screen 2: <game>\party_mon2shot.req holds the PNG path (the file is removed when done).
void MaybeShot() {
    static DWORD lastCheck = 0;
    const DWORD now = GetTickCount();
    if (now - lastCheck < 250) return;
    lastCheck = now;
    const std::wstring req = GameDir() + L"\\party_mon2shot.req";
    HANDLE f = CreateFileW(req.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    char buf[MAX_PATH * 2] = {};
    DWORD n = 0;
    ReadFile(f, buf, sizeof(buf) - 1, &n, nullptr);
    CloseHandle(f);
    DeleteFileW(req.c_str());
    std::string p(buf, n);
    while (!p.empty() && (p.back() == '\r' || p.back() == '\n' || p.back() == ' ')) p.pop_back();
    if (!p.empty()) SaveShot(std::wstring(p.begin(), p.end()));
}

// How old a picture is (ms). The render thread can stamp a new picture after Render read the clock: a negative age, which as an
// unsigned number looked huge - the half was dimmed for a frame, or the whole screen showed the placeholder (the P5/P6 black flicker,
// TheSplitScreenGuy 2026-12-15 / 2026-12-16).
LONG Age(DWORD now, LONG at) { const LONG a = LONG(now - DWORD(at)); return a < 0 ? 0 : a; }
// One screen-2 frame.
void Render() {
    const int n = int(g_matches) < 2 ? 2 : int(g_matches) > kMax ? kMax : int(g_matches);
    const int W = g_bw, H = g_bh;
    const DWORD now = GetTickCount();
    PatBlt(g_mem, 0, 0, W, H, BLACKNESS);
    int state = 1;
    bool anyMatch = false;
    for (int m = 1; m < n; m++) anyMatch |= g_frame[m].w && Age(now, g_frame[m].at) < 6000;   // (loading gaps: keep the last picture)
    if (g_mirror && g_mirrorFrame.w && Age(now, g_mirrorFrame.at) < 1500) {
        state = 3;
        DrawFrame(g_mirrorFrame, Box{0, 0, W, H}, false);
    } else if (anyMatch) {
        state = 2;
        const int on = n - 1;   // matches on our screen: 1 or 2
        for (int k = 0; k < on; k++) {
            Frame& fr = g_frame[k + 1];
            const bool dim = Age(now, fr.at) >= 6000;
            Box area = on == 1 ? Box{0, 0, W, H} : g_layout2 == 1 ? Box{0, H / 2 * k, W, H / 2} : Box{W / 2 * k, 0, W / 2, H};
            DrawFrame(fr, area, dim);
        }
    } else {
        if (!g_phTried) {
            g_phTried = true;
            const std::wstring dir = GameDir() + L"\\party_monitor\\";
            if (!LoadPng(dir + L"screen2_2.png", g_ph[0])) Logf("monitors: no placeholder screen2_2.png");
            LoadPng(dir + L"screen2_3.png", g_ph[1]);
        }
        const Image& p = (n >= 3 && g_ph[1].w) ? g_ph[1] : g_ph[0];
        if (p.w) Blit(p.px.data(), p.w, p.h, Fit(0, 0, W, H, p.w, p.h));
    }
    static DWORD lastRate = 0;
    if (now - lastRate > 10000) {
        if (lastRate) Logf("monitors: pictures per second - match 2: %.1f, match 3: %.1f, main: %.1f", g_frame[1].count / 10.0,
                           g_frame[2].count / 10.0, g_mirrorFrame.count / 10.0);
        if (lastRate && g_frame[1].count && (g_frame[1].dark || g_frame[2].dark))   // (a nearly black picture from the game)
            Logf("monitors: dark pictures (10 s) - match 2: %ld, match 3: %ld", g_frame[1].dark, g_frame[2].dark);
        for (Frame& f : g_frame) { InterlockedExchange(&f.dark, 0); InterlockedExchange(&f.same, 0); InterlockedExchange(&f.repeat, 0); }
        lastRate = now;
        InterlockedExchange(&g_frame[1].count, 0); InterlockedExchange(&g_frame[2].count, 0); InterlockedExchange(&g_mirrorFrame.count, 0);
    }
    if (InterlockedExchange(&g_state, state) != state)
        Logf("monitors: screen 2 shows %s", state == 2 ? "the matches" : state == 3 ? "the main screen" : "the placeholder");
    GdiFlush();
    MaybeShot();
    HDC dc = GetDC(g_wnd);
    if (dc) { BitBlt(dc, 0, 0, W, H, g_mem, 0, 0, SRCCOPY); ReleaseDC(g_wnd, dc); }
}

int Fail(EXCEPTION_POINTERS* ep) {
    InterlockedExchange(&g_failed, 1);
    const uintptr_t at = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
    HMODULE where = nullptr; wchar_t name[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(at), &where) && where)
        GetModuleFileNameW(where, name, MAX_PATH);
    const wchar_t* base = wcsrchr(name, L'\\');
    Logf("monitors: screen 2 failed (code 0x%08lX, %ls+0x%llX) - screen 2 off", ep->ExceptionRecord->ExceptionCode,
         base ? base + 1 : name, (unsigned long long)(at - reinterpret_cast<uintptr_t>(where)));
    return EXCEPTION_EXECUTE_HANDLER;
}
bool SafeFrame() {
    __try { Render(); return true; } __except (Fail(GetExceptionInformation())) { return false; }
}

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_SETCURSOR: SetCursor(nullptr); return TRUE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); return 0; }   // drawn every frame
    case kMsgShow:
        if (w) {
            SetWindowPos(h, HWND_TOPMOST, g_monRect.left, g_monRect.top, g_monRect.right - g_monRect.left,
                         g_monRect.bottom - g_monRect.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            InterlockedExchange(&g_shown, 1);
        } else {
            ShowWindow(h, SW_HIDE);
            InterlockedExchange(&g_shown, 0);
        }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

DWORD WINAPI ScreenThread(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MvC2PartyScreen2";
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassW(&wc);
    g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, wc.lpszClassName,
                            L"MvC2 Party Edition - Screen 2", WS_POPUP, g_monRect.left, g_monRect.top,
                            g_monRect.right - g_monRect.left, g_monRect.bottom - g_monRect.top, nullptr, nullptr,
                            wc.hInstance, nullptr);
    InterlockedExchange(&g_wndReady, g_wnd ? 1 : -1);
    if (!g_wnd) { Logf("monitors: window failed (%lu)", GetLastError()); return 0; }
    Logf("monitors: screen 2 window made at %ld,%ld %ldx%ld", g_monRect.left, g_monRect.top,
         g_monRect.right - g_monRect.left, g_monRect.bottom - g_monRect.top);
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return 0;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        // MvC2 closed (no game-thread updates for a while): screen 2 off, back on with the next Update.
        if (g_wantShow && GetTickCount() - DWORD(g_lastUpdate) > 1500) {
            InterlockedExchange(&g_wantShow, 0);
            ShowWindow(g_wnd, SW_HIDE);
            InterlockedExchange(&g_shown, 0);
            Logf("monitors: screen 2 off (MvC2 not running)");
        }
        if (!g_shown || g_failed || !EnsureCanvas()) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
            continue;
        }
        const DWORD t0 = GetTickCount();
        SafeFrame();
        if (FAILED(DwmFlush())) {   // paced by the desktop compositor; ~60 fps without it
            const DWORD spent = GetTickCount() - t0;
            if (spent < 16) Sleep(16 - spent);
        }
    }
}

struct MonList { HMONITOR game; RECT other; int count; bool found; };
BOOL CALLBACK EnumMon(HMONITOR m, HDC, LPRECT r, LPARAM p) {
    auto* L = reinterpret_cast<MonList*>(p);
    L->count++;
    if (m != L->game && !L->found) { L->other = *r; L->found = true; }
    return TRUE;
}
// The monitor that isn't the game's (the first other one); false with one monitor.
bool OtherMonitor(RECT* out, int* count) {
    MonList L{};
    HWND gw = g_gameWnd;
    L.game = MonitorFromWindow(gw ? gw : GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    EnumDisplayMonitors(nullptr, nullptr, EnumMon, reinterpret_cast<LPARAM>(&L));
    *count = L.count;
    if (!L.found) return false;
    *out = L.other;
    return true;
}
}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }
void Configure(bool enabled, int layout2) { g_enabled = enabled; InterlockedExchange(&g_layout2, layout2 == 1 ? 1 : 0); }
int State() { return g_state; }
void AfterPresent() {}
bool Ours(IDXGISwapChain*) { return false; }
bool SplitOn() { return g_splitOn != 0 && g_shown && g_gdev && !g_failed; }
int ScreenOf(int m, int n) { (void)n; return m == 0 ? 0 : 1; }

void Update(bool wanted, int matches) {
    InterlockedExchange(&g_lastUpdate, LONG(GetTickCount()));
    static DWORD lastMon = 0;
    static bool have2 = false;
    static int monCount = 0;
    const DWORD now = GetTickCount();
    InterlockedExchange(&g_matches, matches);
    InterlockedExchange(&g_mirror, simul::EndedByGameOver() ? 1 : 0);
    wanted = wanted && g_enabled;
    if (wanted && (now - lastMon > 2000 || !lastMon)) {   // monitors can come and go
        lastMon = now;
        RECT r;
        int c = 0;
        const bool h = OtherMonitor(&r, &c);
        if (h != have2 || c != monCount) Logf("monitors: %d monitor(s) attached%s", c, h ? "" : " - screen 2 off");
        have2 = h; monCount = c;
        if (h && memcmp(&r, &g_monRect, sizeof(r)) != 0) {
            g_monRect = r;
            if (g_wnd && g_shown) PostMessageW(g_wnd, kMsgShow, 1, 0);   // moved
        }
    }
    wanted = wanted && have2;
    if (wanted && g_wndReady == 0) {
        InterlockedExchange(&g_wndReady, 2);   // starting
        CloseHandle(CreateThread(nullptr, 0, ScreenThread, nullptr, 0, nullptr));
    }
    if (g_wnd && g_wndReady == 1 && (wanted ? 1 : 0) != g_wantShow) {
        InterlockedExchange(&g_wantShow, wanted ? 1 : 0);
        PostMessageW(g_wnd, kMsgShow, wanted ? 1 : 0, 0);
        Logf("monitors: screen 2 %s", wanted ? "on" : "off");
    }
    InterlockedExchange(&g_splitOn, (wanted && simul::Active()) ? 1 : 0);
}

namespace {
// Is p a COM object whose vtable lives in d3d11.dll?
bool D3dObject(void* p) {
    static uintptr_t lo = 0, hi = 0;
    if (!lo) {
        HMODULE d3d = GetModuleHandleW(L"d3d11.dll");
        if (!d3d) return false;
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(d3d);
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(reinterpret_cast<uint8_t*>(d3d) + dos->e_lfanew);
        lo = reinterpret_cast<uintptr_t>(d3d); hi = lo + nt->OptionalHeader.SizeOfImage;
    }
    const uintptr_t vt = *reinterpret_cast<uintptr_t*>(p);
    return vt >= lo && vt < hi;
}
// The D3D context the draw thread just drew on (shaderfx's draw hooks): the game records each frame on deferred
// contexts and plays the command lists back on the immediate context later (shaderfx HkExec).
void FindDrawContext(uintptr_t) {
    auto* c = static_cast<ID3D11DeviceContext*>(shaderfx::LastDrawContext());
    if (c == g_drawCtx) return;
    Rel(g_drawCtx);
    if (!c) return;
    c->AddRef();
    g_drawCtx = c;
    static int said = 0;
    if (said < 4) {
        said++;
        ID3D11DeviceContext* imm = nullptr;
        g_gdev->GetImmediateContext(&imm);
        Logf("monitors: game draw context %p is %s (%s the immediate context)", (void*)c,
             c->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED ? "DEFERRED" : "immediate", imm == c ? "same as" : "not");
        if (imm) imm->Release();
    }
}
// (old search through the game's context object: found nothing, 2026-12-16)
[[maybe_unused]] void FindDrawContextInObject(uintptr_t gctx) {
    if (!gctx || gctx == g_drawCtxObj) return;
    g_drawCtxObj = gctx;
    Rel(g_drawCtx);
    for (int depth = 0; depth < 2 && !g_drawCtx; depth++) {
        for (int off = 0; off < 0x400 && !g_drawCtx; off += 8) {
            __try {
                void* p = *reinterpret_cast<void**>(gctx + off);
                if (!p) continue;
                if (depth == 1) {   // a pointer to an object that holds the context
                    for (int o2 = 0; o2 < 0x100 && !g_drawCtx; o2 += 8) {
                        void* q = *reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(p) + o2);
                        if (!q || !D3dObject(q)) continue;
                        ID3D11DeviceContext* c = nullptr;
                        if (SUCCEEDED(static_cast<IUnknown*>(q)->QueryInterface(__uuidof(ID3D11DeviceContext), reinterpret_cast<void**>(&c))) && c) {
                            g_drawCtx = c;
                            Logf("monitors: game draw context at +0x%X -> +0x%X", off, o2);
                        }
                    }
                    continue;
                }
                if (!D3dObject(p)) continue;
                ID3D11DeviceContext* c = nullptr;
                if (SUCCEEDED(static_cast<IUnknown*>(p)->QueryInterface(__uuidof(ID3D11DeviceContext), reinterpret_cast<void**>(&c))) && c) {
                    g_drawCtx = c;
                    Logf("monitors: game draw context at +0x%X", off);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    if (!g_drawCtx) { Logf("monitors: no D3D context in the game's context object - copies go on the immediate context"); return; }
    ID3D11DeviceContext* imm = nullptr;
    g_gdev->GetImmediateContext(&imm);
    Logf("monitors: game draw context is %s (%s the immediate context)",
         g_drawCtx->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED ? "DEFERRED" : "immediate", imm == g_drawCtx ? "same as" : "not");
    if (imm) imm->Release();
}
}  // namespace

// ---- copies at the real D3D order (2026-12-16) ----
// The game's draw function only records its drawing (MT Framework draw packets); the D3D calls come later on its
// render thread, all three matches inside ONE bind of the render target (no clear, no viewport between them), and the
// target is one of two textures taking turns frame by frame. Copying right after DrawPerMonitor's draw calls read the
// target before any of the frame was drawn: the last frame's picture, match 1 - so both halves of screen 2 showed
// match 1 (TheSplitScreenGuy 2026-12-15). Now the draw thread notes which matches it drew, in order (CopyMatch, EndSplitFrame), and
// simul.cpp records a numbered one-pixel clear (the marker) right after each second-screen match's draw; at marker k
// among the D3D calls (shaderfx SetViewportMarker) the bound target holds plan match k's finished picture: copied then.
namespace {
struct Plan { int n = 0; int order[kMax] = {}; int rect[4] = {}; };
Plan g_building;                 // draw thread
Plan g_plans[2]; volatile LONG g_planSeq = 0;   // finished plans (EndSplitFrame), newest = g_plans[g_planSeq & 1]
int g_marksNow = 0, g_marksLast = -1, g_markDiag = 0;   // render thread (the marker / present)
unsigned g_markDone = 0;   // markers already copied this frame (bit k; a marker's viewport can come twice)
// The match target the game bound last (render thread): one of its two 2048x1024 textures (the size and format of
// g_target), AddRef'd. A small cache of views already looked at keeps the per-bind cost to a compare.
ID3D11Texture2D* g_matchTex = nullptr;
struct SeenView { ID3D11RenderTargetView* v; ID3D11Texture2D* t; };   // t null = not a match target
SeenView g_seen[8] = {};
int g_seenNext = 0;
void OnBind(ID3D11RenderTargetView* v) {
    if (!g_target) return;
    ID3D11Texture2D* hit = nullptr;
    bool known = false;
    for (const SeenView& s : g_seen) if (s.v == v) { hit = s.t; known = true; break; }
    if (!known) {
        D3D11_TEXTURE2D_DESC want; g_target->GetDesc(&want);
        ID3D11Resource* r = nullptr;
        v->GetResource(&r);
        ID3D11Texture2D* t = nullptr;
        if (r) { r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)); r->Release(); }
        if (t) {
            D3D11_TEXTURE2D_DESC d; t->GetDesc(&d);
            if (d.Width == want.Width && d.Height == want.Height && d.Format == want.Format) hit = t;
            t->Release();   // (the game keeps its targets alive; the cache only compares pointers)
        }
        g_seen[g_seenNext] = {v, hit};
        g_seenNext = (g_seenNext + 1) % 8;
    }
    if (hit && hit != g_matchTex) { if (g_matchTex) g_matchTex->Release(); g_matchTex = hit; hit->AddRef(); }
}
ID3D11Texture2D* MatchTex() { if (g_matchTex) g_matchTex->AddRef(); return g_matchTex; }
void OnMarker(ID3D11DeviceContext* c, int j) {
    if (j < 0 || j >= 8 || (g_markDone & (1u << j))) return;
    g_markDone |= 1u << j;
    g_marksNow++;
    if (!g_splitOn || g_failed || !g_gdev) return;
    static int noCopy = -1;   // diagnostics: party.ini [debug] mon2NoCopy=1 = no copies (frame-rate cost check)
    if (noCopy < 0) noCopy = GetPrivateProfileIntW(L"debug", L"mon2NoCopy", 0, (GameDir() + L"\\party.ini").c_str());
    if (noCopy) return;
    const LONG seq = g_planSeq;
    if (!seq) return;
    const Plan& p = g_plans[seq & 1];
    if (j < 0 || j >= p.n) return;
    const int m = p.order[j], *gr = p.rect;
    if (m < 1 || m >= kMax) return;
    ID3D11Texture2D* rt = MatchTex();
    if (!rt) return;
    D3D11_TEXTURE2D_DESC d;
    rt->GetDesc(&d);
    if (gr[2] > gr[0] && gr[3] > gr[1] && UINT(gr[2]) <= d.Width && UINT(gr[3]) <= d.Height) {
        D3D11_BOX box{UINT(gr[0]), UINT(gr[1]), 0, UINT(gr[2]), UINT(gr[3]), 1};
        CopyInto(g_reader[m], g_frame[m], c, rt, &box);
    }
    rt->Release();
}
}  // namespace

void CopyMatch(int m, const int* gr, uintptr_t) {
    if (m < 1 || m >= kMax || !g_gdev || g_failed) return;
    static ID3D11DeviceContext* hooked = nullptr;
    ID3D11DeviceContext* imm = nullptr;
    g_gdev->GetImmediateContext(&imm);
    if (imm && imm != hooked) { hooked = imm; shaderfx::SetViewportMarker(&OnMarker, &OnBind, imm); }
    if (imm) imm->Release();
    shaderfx::KeepLightView(g_building.n);   // (this match's camera + lights, for the pass at its marker)
    if (g_building.n < kMax) g_building.order[g_building.n++] = m;
    memcpy(g_building.rect, gr, sizeof(g_building.rect));
}
void EndSplitFrame(int) {
    if (!g_building.n) return;
    shaderfx::KeepLightView(-1);   // (the main screen's match was drawn last)
    const LONG next = g_planSeq + 1;
    g_plans[next & 1] = g_building;
    InterlockedExchange(&g_planSeq, next);
    g_building.n = 0;
}

// (the copy right after the draw, before 2026-12-16: kept for reference, unused)
[[maybe_unused]] void CopyMatchAtDraw(int m, const int* gr, uintptr_t gameCtx) {
    if (m < 1 || m >= kMax || !g_gdev || g_failed) return;
    if (!g_copyThread) {
        g_copyThread = GetCurrentThreadId();
        Logf("monitors: copies on thread %lu, present on thread %lu", g_copyThread, g_presentThread);
    }
    FindDrawContext(gameCtx);
    ID3D11DeviceContext* ctx = nullptr;
    g_gdev->GetImmediateContext(&ctx);
    if (!ctx) return;
    ID3D11DeviceContext* rec = g_drawCtx && g_drawCtx->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED ? g_drawCtx : ctx;
    ID3D11Texture2D* rt = BoundTarget(ctx);
    if (!rt && g_target) { rt = g_target; rt->AddRef(); }   // unbound after the draw: the one seen during it
    static int logged = 0;
    if (rt) {
        D3D11_TEXTURE2D_DESC d;
        rt->GetDesc(&d);
        if (logged < 1) {
            logged++;
            Logf("monitors: render target %ux%u fmt %d samples %u, game rect %d,%d-%d,%d", d.Width, d.Height,
                 int(d.Format), d.SampleDesc.Count, gr[0], gr[1], gr[2], gr[3]);
        }
        if (gr[2] > gr[0] && gr[3] > gr[1] && UINT(gr[2]) <= d.Width && UINT(gr[3]) <= d.Height) {
            D3D11_BOX box{UINT(gr[0]), UINT(gr[1]), 0, UINT(gr[2]), UINT(gr[3]), 1};
            CopyInto(g_reader[m], g_frame[m], ctx, rt, &box, rec);
        }
        Rel(rt);
    } else if (logged < 2) {
        logged = 2;
        Logf("monitors: no render target bound after a match draw - screen 2 can't copy");
    }
    Rel(ctx);
}

// The game's render-target object (draw hook's rt): finds the D3D texture it holds - a pointer whose vtable is
// inside d3d11.dll and that is a render target view or texture of the given size.
void NoteTargetObject(uintptr_t obj, int w, int h) {
    if (!g_gdev || g_target || !obj) return;
    static int tries = 0;
    if (tries > 5) return;
    tries++;
    HMODULE d3d = GetModuleHandleW(L"d3d11.dll");
    uintptr_t lo = reinterpret_cast<uintptr_t>(d3d), hi = lo + 0x400000;
    for (int off = 0; off < 0x200; off += 8) {
        __try {
            void* p = *reinterpret_cast<void**>(obj + off);
            if (!p) continue;
            const uintptr_t vt = *reinterpret_cast<uintptr_t*>(p);
            if (vt < lo || vt >= hi) continue;
            IUnknown* u = static_cast<IUnknown*>(p);
            ID3D11Texture2D* tex = nullptr;
            ID3D11RenderTargetView* rtv = nullptr;
            if (SUCCEEDED(u->QueryInterface(__uuidof(ID3D11RenderTargetView), reinterpret_cast<void**>(&rtv))) && rtv) {
                ID3D11Resource* res = nullptr;
                rtv->GetResource(&res);
                rtv->Release();
                if (res) { res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex)); res->Release(); }
            } else {
                u->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex));
            }
            if (!tex) continue;
            D3D11_TEXTURE2D_DESC d;
            tex->GetDesc(&d);
            if (int(d.Width) == w && int(d.Height) == h && (d.BindFlags & D3D11_BIND_RENDER_TARGET)) {
                Logf("monitors: game render target found at +0x%X (%ux%u fmt %d samples %u)", off, d.Width, d.Height,
                     int(d.Format), d.SampleDesc.Count);
                g_target = tex;
                return;
            }
            tex->Release();
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (tries == 5) Logf("monitors: no D3D texture found in the game's render target object");
}
void NoteTarget() {
    if (!g_gdev || g_target) return;
    ID3D11DeviceContext* ctx = nullptr;
    g_gdev->GetImmediateContext(&ctx);
    if (!ctx) return;
    ID3D11Texture2D* rt = BoundTarget(ctx);
    ctx->Release();
    if (!rt) return;
    D3D11_TEXTURE2D_DESC d;
    rt->GetDesc(&d);
    Logf("monitors: game render target noted (%ux%u fmt %d)", d.Width, d.Height, int(d.Format));
    g_target = rt;   // (keeps the reference)
}

void OnPresent(IDXGISwapChain* sc) {
    DXGI_SWAP_CHAIN_DESC sd{};
    if (!g_gameWnd && SUCCEEDED(sc->GetDesc(&sd))) g_gameWnd = sd.OutputWindow;
    if (!g_presentThread) g_presentThread = GetCurrentThreadId();
    // the markers seen this frame (OnMarker): logged when the count changes (it should be the second screen's matches)
    if (g_splitOn && g_marksNow != g_marksLast && g_markDiag < 12) {
        g_markDiag++;
        const LONG seq = g_planSeq;
        Logf("monitors: %d marker(s) a frame, %d second-screen match(es) drawn", g_marksNow, seq ? g_plans[seq & 1].n : 0);
    }
    g_markDone = 0;
    g_marksLast = g_splitOn ? g_marksNow : -1;
    g_marksNow = 0;
    ID3D11Device* dev = nullptr;
    if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) || !dev) return;
    if (dev != g_gdev) { FreeReaders(); g_gdev = dev; }
    dev->Release();   // (the game keeps it alive)
    // After the game ended: hand screen 2 the main screen.
    if (g_mirror && g_shown && !g_failed) {
        ID3D11Texture2D* bb = nullptr;
        if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb))) && bb) {
            ID3D11DeviceContext* ctx = nullptr;
            g_gdev->GetImmediateContext(&ctx);
            if (ctx) { CopyInto(g_mirrorReader, g_mirrorFrame, ctx, bb, nullptr); ctx->Release(); }
            bb->Release();
        }
    }
}
}  // namespace monitors
