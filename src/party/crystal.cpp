#include "crystal.h"

#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <cmath>

#include "crystal_png.h"

namespace crystal {
namespace {

constexpr int kCell = 256;
struct Sheet { int w, h; std::vector<uint8_t> px; };
Sheet g_core{2048, 768, {}}, g_cut{1280, 1024, {}};   // R outline, G body grey, B light, A body alpha; top-down
std::atomic<int> g_state{0};   // 0 not asked, 1 decoding, 2 there, 3 failed

template <class T> void Rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

bool Decode(const unsigned char* png, size_t n, Sheet& out) {
    IWICImagingFactory* f = nullptr;
    IWICStream* s = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICFormatConverter* cv = nullptr;
    UINT w = 0, h = 0;
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) && SUCCEEDED(f->CreateStream(&s)) &&
              SUCCEEDED(s->InitializeFromMemory(const_cast<BYTE*>(png), DWORD(n))) &&
              SUCCEEDED(f->CreateDecoderFromStream(s, nullptr, WICDecodeMetadataCacheOnLoad, &dec)) && SUCCEEDED(dec->GetFrame(0, &fr)) &&
              SUCCEEDED(f->CreateFormatConverter(&cv)) &&
              SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
              SUCCEEDED(cv->GetSize(&w, &h)) && int(w) == out.w && int(h) == out.h;
    if (ok) {
        out.px.resize(size_t(w) * h * 4);
        ok = SUCCEEDED(cv->CopyPixels(nullptr, w * 4, UINT(out.px.size()), out.px.data()));
    }
    Rel(cv); Rel(fr); Rel(dec); Rel(s); Rel(f);
    return ok;
}

DWORD WINAPI Load(void*) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool ok = Decode(kCrystalPng, sizeof(kCrystalPng), g_core) && Decode(kCrystalPiecesPng, sizeof(kCrystalPiecesPng), g_cut);
    if (SUCCEEDED(co)) CoUninitialize();
    g_state = ok ? 2 : 3;
    return 0;
}

BOOL CALLBACK Biggest(HWND w, LPARAM p) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    RECT r;
    if (pid != GetCurrentProcessId() || !IsWindowVisible(w) || !GetClientRect(w, &r)) return TRUE;
    auto* best = reinterpret_cast<int*>(p);
    *best = (std::max)(*best, int(r.bottom));
    return TRUE;
}

}  // namespace

bool Ready() {
    int want = 0;
    if (g_state.compare_exchange_strong(want, 1)) {
        HANDLE t = CreateThread(nullptr, 0, Load, nullptr, 0, nullptr);
        if (t) CloseHandle(t); else g_state = 3;
    }
    return g_state == 2;
}

int Size() {
    static int size = 0;
    static DWORD at = 0;
    const DWORD now = GetTickCount();
    if (!size || now - at > 2000) {
        at = now;
        int h = 0;
        EnumWindows(Biggest, reinterpret_cast<LPARAM>(&h));
        size = h > 1300 || h <= 0 ? 256 : h > 640 ? 128 : 64;
    }
    return size;
}

void Paint(const Look& l, const gfx::Image& under, int size, gfx::Image* out) {
    const int step = kCell / size;
    out->width = out->height = uint32_t(size);
    out->px.assign(size_t(size) * size, 0);
    if (g_state != 2 || under.px.size() != size_t(kCell) * kCell) return;
    auto chan = [](uint32_t argb, int k) { return float(argb >> (16 - 8 * k) & 255); };   // k: 0 red, 1 green, 2 blue
    auto cellAt = [](const Sheet& s, int col, int row, int x, int y) { return &s.px[(size_t(row * kCell + y) * s.w + size_t(col * kCell + x)) * 4]; };
    // Outline (black), body (its colour x grey) and white light of one texel, k = how much of it
    auto put = [&](float* c, const uint8_t* s, float f, bool line) {
        const float o = s[0] / 255.f * f, g = s[1] / 255.f, w = s[2] / 255.f * f, a = s[3] / 255.f * f;
        for (int k = 0; k < 3; k++) {
            c[k] -= c[k] * o;
            c[k] += (chan(l.body, k) * g - c[k]) * a;
            c[k] += (255.f - c[k]) * w;
            if (line) c[k] += (chan(l.line, k) - c[k]) * a;
        }
    };
    int fx = 0, fy = 0;   // the piece on its way out: up to 40 texels from its place, fading
    if (l.fly && l.gone) {
        const float dir = (105.f - (l.gone - 0.5f) * 360.f / l.pieces) * 3.14159265f / 180.f, reach = 2.4f * l.fly;
        fx = int(lroundf(cosf(dir) * reach)); fy = -int(lroundf(sinf(dir) * reach));
    }
    std::vector<float> sum(size_t(size) * size * 3, 0.f);
    for (int y = 0; y < kCell; y++)
        for (int x = 0; x < kCell; x++) {
            const uint32_t u = under.px[size_t(kCell - 1 - y) * kCell + x];
            float c[3] = {float(u & 255), float(u >> 8 & 255), float(u >> 16 & 255)};
            if (l.empty) {
                const uint8_t* e = cellAt(g_core, 4, 0, x, y);
                const float a = e[3] / 255.f, g = e[1] / 255.f;
                for (int k = 0; k < 3; k++) c[k] += (chan(kCrystalEmptyTint, k) * g - c[k]) * a;
            }
            if (l.pieces) {
                for (int i = l.gone; i < l.pieces; i++) put(c, cellAt(g_cut, i, l.pieces - 2, x, y), 1.f, false);
                const int px = x - fx, py = y - fy;
                if (l.fly && l.gone && px >= 0 && py >= 0 && px < kCell && py < kCell) put(c, cellAt(g_cut, l.gone - 1, l.pieces - 2, px, py), 1.f - float(l.fly * l.fly) / 361.f, false);
            } else if (y >= l.from) {
                put(c, cellAt(g_core, l.cell % 8, l.cell / 8, x, y), 1.f, l.line && l.from > 0 && y < l.from + 5);
            }
            float* t = &sum[(size_t(size - 1 - y / step) * size + x / step) * 3];
            for (int k = 0; k < 3; k++) t[k] += c[k];
        }
    const float n = 1.f / float(step * step);
    for (size_t i = 0; i < out->px.size(); i++) {
        auto b = [&](int k) { return uint32_t((std::min)(255.f, (std::max)(0.f, sum[i * 3 + k] * n + 0.5f))); };
        out->px[i] = 0xFF000000u | b(2) << 16 | b(1) << 8 | b(0);
    }
}

}  // namespace crystal
