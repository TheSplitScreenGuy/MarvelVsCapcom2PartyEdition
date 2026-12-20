// Character select sphere: party colours + disco beams (selfx.h).
#include "selfx.h"
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <cstdarg>
#include <algorithm>
#include "logdir.h"

namespace selfx {
namespace {

void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char b[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof(b), fmt, a);
    va_end(a);
    g_log(b);
}

volatile LONG g_enabled = 1, g_active = 0;
std::wstring g_dir;

struct Vtx {          // prim 0x4000 vertex (overlay.cpp / atmos.cpp)
    float x, y, z;
    float u, v;
    uint32_t argb;
    uint32_t offset;
};
static_assert(sizeof(Vtx) == 0x1C, "vertex size");

constexpr uint32_t kAdd = 0x12;   // state 1: src alpha + one (atmos kAdd)

void Hsv(float h, float s, float v, float* r, float* g, float* b) {
    h -= std::floor(h);
    const float k[3] = {5.f, 3.f, 1.f};
    float* o[3] = {r, g, b};
    for (int i = 0; i < 3; i++) {
        float q = std::fmod(k[i] + h * 6.f, 6.f);
        float m = (std::min)((std::min)(q, 4.f - q), 1.f);
        *o[i] = v - v * s * (std::max)(0.f, m);
    }
}
uint32_t Argb(float a, float r, float g, float b) {
    auto c = [](float x) { return uint32_t((x < 0.f ? 0.f : x > 1.f ? 1.f : x) * 255.f + 0.5f); };
    return c(a) << 24 | c(r) << 16 | c(g) << 8 | c(b);
}

void Put(std::vector<uint8_t>& o, const void* p, size_t n) {
    o.insert(o.end(), reinterpret_cast<const uint8_t*>(p), reinterpret_cast<const uint8_t*>(p) + n);
}
void Header(std::vector<uint8_t>& o, uint32_t kind, uint32_t size, uint32_t count, uint32_t tex) {
    uint32_t h[6] = {kind, size, count, tex, 0, 0};
    Put(o, h, sizeof(h));
}
void State(std::vector<uint8_t>& o, uint32_t kind, uint32_t v) {
    Header(o, kind, 4, 1, 0);
    Put(o, &v, 4);
}
void Quad(std::vector<uint8_t>& o, const Vtx* v) {   // strip order TL, BL, TR, BR
    Header(o, 0x4000, 4 * sizeof(Vtx), 4, 0xFFFF);
    Put(o, v, 4 * sizeof(Vtx));
}

// Which draws are the wireframe sphere (decided from a select frame dump, logs\cmds_select.txt).
// [debug] sphereTex = texture id to tint instead (hex, tests).
bool IsSphere(const uint32_t* h, const float* model) {
    const uint32_t tex = h[3] & 0xFFFF;
    static int dbg = -2;
    if (dbg == -2) {
        dbg = -1;
        wchar_t v[16] = {};
        if (!g_dir.empty()) GetPrivateProfileStringW(L"debug", L"sphereTex", L"", v, 16, (g_dir + L"\\party.ini").c_str());
        if (v[0]) dbg = int(wcstol(v, nullptr, 16));
    }
    if (dbg >= 0) return tex == uint32_t(dbg);
    // The wireframe: texture 0x81A on the sphere (model centre (0, 190, 0), vertices at radius ~200; the 2026-12-18
    // dump: ~970 small strips of 3..8 vertices). The "SELECT" lettering arcs share the texture at y 189: left alone.
    return tex == 0x81A && model && std::fabs(model[12]) < 0.5f && std::fabs(model[13] - 190.f) < 0.5f && std::fabs(model[14]) < 0.5f;
}

// One beam from the screen centre at angle ang (screen-space radians): three stations along it (st, in y-NDC units
// times kLen), half-widths wd and alphas al at each; a solid band with a thin soft edge each side (TheSplitScreenGuy 2026-12-18:
// soft-edged beams looked "too blurry"); two lengthwise pieces, each = left edge, core, right edge.
void OneBeam(std::vector<uint8_t>& o, float ang, float r, float g, float b, float bright, const float* st, const float* wd,
             const float* al, float z) {
    constexpr float kAspect = 9.f / 16.f;   // x NDC per y NDC, for even angles on a 16:9 screen
    constexpr float kLen = 2.5f;            // in y-NDC units: past every edge / corner
    constexpr float kCore = 0.88f;          // the solid part of the half-width
    const float dx = std::cos(ang), dy = std::sin(ang);
    const float nx = -dy * kAspect, ny = dx;   // the beam's sideways direction on screen
    float px[3], py[3];
    uint32_t cc[3];
    for (int k = 0; k < 3; k++) { px[k] = dx * kLen * st[k] * kAspect; py[k] = dy * kLen * st[k]; cc[k] = Argb(al[k] * bright, r, g, b); }
    const uint32_t e0 = Argb(0.f, r, g, b);
    for (int k = 0; k < 2; k++) {
        const float w0 = wd[k], w1 = wd[k + 1];
        auto P = [&](int s, float side, float w, uint32_t c) {   // station s, side in -1..1 of half-width w
            return Vtx{px[s] + nx * w * side, py[s] + ny * w * side, z, 0, 0, c, 0};
        };
        Vtx le[4] = {P(k, -1.f, w0, e0), P(k + 1, -1.f, w1, e0), P(k, -kCore, w0, cc[k]), P(k + 1, -kCore, w1, cc[k + 1])};
        Vtx co[4] = {P(k, -kCore, w0, cc[k]), P(k + 1, -kCore, w1, cc[k + 1]), P(k, kCore, w0, cc[k]), P(k + 1, kCore, w1, cc[k + 1])};
        Vtx ri[4] = {P(k, kCore, w0, cc[k]), P(k + 1, kCore, w1, cc[k + 1]), P(k, 1.f, w0, e0), P(k + 1, 1.f, w1, e0)};
        Quad(o, le);
        Quad(o, co);
        Quad(o, ri);
    }
}

// Beams (TheSplitScreenGuy 2026-12-18: "originate from the center of the screen, pointing at different directions towards the edges";
// then "add more thinner beams that move faster"): two fans from the screen centre, each beam its own colour on the
// wheel (the wheel turns with the sphere's tint), widening outwards, brightest past the sphere (it covers the middle),
// fading at the screen's edges.
//   - kBeams wide beams, evenly spread, the fan turning slowly (a lap in ~70 s), each swaying a little;
//   - kThin thin beams turning the other way ~4x as fast (a lap in ~17 s), swaying quicker and flickering a little.
void Beams(std::vector<uint8_t>& o, float t, float hue, float z) {
    constexpr int kBeams = 10, kThin = 16;
    const float st[3] = {0.f, 0.55f, 1.f};
    {
        const float wd[3] = {0.012f, 0.13f, 0.24f}, al[3] = {0.28f, 0.42f, 0.12f};
        for (int i = 0; i < kBeams; i++) {
            const float ph = i * 6.2832f / kBeams;
            const float ang = ph + t * 0.09f + 0.16f * std::sin(t * (0.37f + 0.05f * (i % 3)) + ph * 2.f);
            float r, g, b;
            Hsv(hue + i / float(kBeams), 0.85f, 1.f, &r, &g, &b);
            OneBeam(o, ang, r, g, b, 0.75f + 0.25f * std::sin(t * 1.3f + ph * 2.3f), st, wd, al, z);
        }
    }
    {
        const float wd[3] = {0.004f, 0.03f, 0.055f}, al[3] = {0.3f, 0.5f, 0.15f};
        for (int i = 0; i < kThin; i++) {
            const float ph = (i + 0.5f) * 6.2832f / kThin;
            const float ang = ph - t * 0.37f + 0.22f * std::sin(t * (1.1f + 0.15f * (i % 4)) + ph * 3.f);
            float r, g, b;
            Hsv(hue + 0.5f + i / float(kThin), 0.6f, 1.f, &r, &g, &b);
            const float flick = 0.7f + 0.3f * std::sin(t * (4.f + 0.7f * (i % 5)) + ph * 5.f);
            OneBeam(o, ang, r, g, b, flick, st, wd, al, z);
        }
    }
}
// Disco-ball spots: soft dots of light sweeping slowly sideways over the backdrop, as from a turning mirror ball
// (points on a turning sphere, the front half shown; brighter towards the middle of their sweep).
void Spots(std::vector<uint8_t>& o, float t, float hue, float z) {
    constexpr int kN = 46;
    const float spin = t * 0.16f;
    for (int k = 0; k < kN; k++) {
        const float lat = std::asin(-0.92f + 1.84f * (k + 0.5f) / kN);
        const float lon = k * 2.39996f + spin;
        const float c = std::cos(lon);
        if (c < 0.08f) continue;   // the back half
        const float x = 1.15f * std::sin(lon) * std::cos(lat), y = 0.18f + 1.05f * std::sin(lat);
        float r, g, b;
        Hsv(hue + k * 0.137f, 0.55f, 1.f, &r, &g, &b);
        const float a = 0.8f * c * (0.8f + 0.2f * std::sin(t * 2.1f + k));
        const float rx = 0.04f + 0.035f * c, ry = rx * 16.f / 9.f;
        const uint32_t cc = Argb(a, r, g, b), ce = Argb(0.f, r, g, b);
        const float xs[3] = {x - rx, x, x + rx}, ys[3] = {y + ry, y, y - ry};
        for (int qy = 0; qy < 2; qy++)
            for (int qx = 0; qx < 2; qx++) {
                auto col = [&](int ix, int iy) { return ix == 1 && iy == 1 ? cc : ce; };
                Vtx v[4] = {{xs[qx], ys[qy], z, 0, 0, col(qx, qy), 0}, {xs[qx], ys[qy + 1], z, 0, 0, col(qx, qy + 1), 0},
                            {xs[qx + 1], ys[qy], z, 0, 0, col(qx + 1, qy), 0}, {xs[qx + 1], ys[qy + 1], z, 0, 0, col(qx + 1, qy + 1), 0}};
                Quad(o, v);
            }
    }
}

// Depth (0 near .. 1 far) of a model-space point through the frame's model (kind 7) and projection (kind 4).
bool Depth(const float* M, const float* P, float x, float y, float z, float* d) {
    const float v[4] = {x, y, z, 1.f};
    float e[4], c[4];
    for (int j = 0; j < 4; j++) e[j] = v[0] * M[j] + v[1] * M[4 + j] + v[2] * M[8 + j] + v[3] * M[12 + j];
    for (int j = 0; j < 4; j++) c[j] = e[0] * P[j] + e[1] * P[4 + j] + e[2] * P[8 + j] + e[3] * P[12 + j];
    if (!(std::fabs(c[3]) > 1e-6f)) return false;
    *d = c[2] / c[3];
    return true;
}

void Dump(const uint8_t* buf, int bytes, int count) {
    FILE* f = nullptr;
    wchar_t fp[MAX_PATH];   // (a buffer, not a std::wstring: this function uses __try)
    swprintf_s(fp, L"%s\\cmds_select.txt", partylog::Dir().c_str());
    if (_wfopen_s(&f, fp, L"w") || !f) return;
    const uint8_t* p = buf;
    const uint8_t* end = buf + bytes;
    const float* model = nullptr;
    __try {
        for (int i = 0; i < count && p + 0x18 <= end; i++) {
            auto* h = reinterpret_cast<const uint32_t*>(p);
            auto* d = reinterpret_cast<const float*>(p + 0x18);
            if (h[0] == 7 && h[1] == 0x40) model = d;
            fprintf(f, "#%d kind=%X size=%X count=%u tex=%X", i, h[0], h[1], h[2], h[3]);
            if (h[0] < 0x100 && h[1] == 4) fprintf(f, " val=%X", *reinterpret_cast<const uint32_t*>(d));
            if (h[0] == 7 && h[1] == 0x40) fprintf(f, " t=(%.1f %.1f %.1f) r0=(%.2f %.2f %.2f)", d[12], d[13], d[14], d[0], d[1], d[2]);
            if (h[0] >= 0x2000 && h[0] <= 0x2003 && h[2] && h[1] % h[2] == 0) {
                const uint32_t stride = h[1] / h[2] / 4;
                auto* du = reinterpret_cast<const uint32_t*>(d);
                fprintf(f, " stride=%u v0=(%.1f %.1f %.1f) col0=%08X", stride, d[0], d[1], d[2], stride > 8 ? du[8] : 0);
                if (h[2] > 1 && stride > 8) fprintf(f, " col1=%08X", du[stride + 8]);
                if (model) fprintf(f, " model.t=(%.1f %.1f %.1f)", model[12], model[13], model[14]);
            }
            if (h[0] == 0x4000 && h[2]) {
                auto* du = reinterpret_cast<const uint32_t*>(d);
                fprintf(f, " v0=(%.3f %.3f %.3f) col0=%08X", d[0], d[1], d[2], du[5]);
            }
            fprintf(f, "\n");
            p += 0x18 + h[1];
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(f, "!! exception\n");
    }
    fclose(f);
}

}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }
bool Enabled() { return g_enabled != 0; }
void SetEnabled(bool on) { InterlockedExchange(&g_enabled, on ? 1 : 0); }
void SetActive(bool on) {
    if ((g_active != 0) != on) Logf("selfx: select sphere %s%s", on ? "on" : "off", on && !g_enabled ? " (setting off)" : "");
    InterlockedExchange(&g_active, on ? 1 : 0);
}
void SetGameDir(const wchar_t* dir) { g_dir = dir ? dir : L""; }

void CheckDumpFlag(const uint8_t* buf, int bytes, int count, ULONGLONG now) {
    static ULONGLONG lastFlagCheck = 0;
    if (now - lastFlagCheck <= 1000 || g_dir.empty()) return;
    lastFlagCheck = now;
    const std::wstring flag = g_dir + L"\\selfx_dump.flag";
    if (GetFileAttributesW(flag.c_str()) != INVALID_FILE_ATTRIBUTES) {
        DeleteFileW(flag.c_str());
        Dump(buf, bytes, count);
        Logf("selfx: select frame dumped (%d commands, %d bytes) -> logs\\cmds_select.txt", count, bytes);
    }
}

// Where the light goes (first pass): right after the backdrop (the 0x819 draws before the first portrait, model at
// z -750, vertices ~1500 away), at a depth between the backdrop's nearest point and the sphere's farthest one - so
// it lights the backdrop and everything else (sphere, tiles, cards, panels, the mod's overlays) covers it.
struct Plan { int after = -1; float bdNear = 2.f, sphFar = -1.f; };
bool PlanFrame(const uint8_t* buf, int bytes, int count, Plan& pl) {
    const uint8_t* p = buf;
    const uint8_t* end = buf + bytes;
    const float *model = nullptr, *proj = nullptr;
    bool portrait = false;
    __try {
        for (int i = 0; i < count && p + 0x18 <= end; i++) {
            auto* h = reinterpret_cast<const uint32_t*>(p);
            const size_t len = 0x18 + size_t(h[1]);
            if (p + len > end) break;
            auto* d = reinterpret_cast<const float*>(p + 0x18);
            const uint32_t tex = h[3] & 0xFFFF;
            if (h[0] == 4 && h[1] == 0x80) proj = d;
            else if (h[0] == 7 && h[1] == 0x40) model = d;
            else if (h[0] >= 0x2000 && h[0] <= 0x2003 && h[2] && h[1] % h[2] == 0 && h[1] / h[2] >= 0x24 && model && proj) {
                const uint32_t stride = h[1] / h[2] / 4;
                if (tex == 0x81B) portrait = true;
                const bool bd = !portrait && tex == 0x819 && model[14] < -500.f;
                const bool sph = IsSphere(h, model);
                if (bd || sph)
                    for (uint32_t v = 0; v < h[2]; v++) {
                        const float* fv = d + v * stride;
                        float z;
                        if (!Depth(model, proj, fv[0], fv[1], fv[2], &z) || z < 0.f || z > 1.f) continue;
                        if (bd) pl.bdNear = (std::min)(pl.bdNear, z);
                        else pl.sphFar = (std::max)(pl.sphFar, z);
                    }
                if (bd) pl.after = i;
            }
            p += len;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

// The frame copied into out with the sphere tinted and the light put in (no objects here: __try).
bool Walk(const uint8_t* buf, int bytes, int count, std::vector<uint8_t>& out, float t, float hue, const Plan& pl, float lz,
          int& n, int& tinted, bool& lightDone) {
    const uint8_t* p = buf;
    const uint8_t* end = buf + bytes;
    const float* model = nullptr;
    uint32_t st1 = 0, st2 = 0, st8 = 0;
    bool seen1 = false, seen2 = false, seen8 = false;
    __try {
        for (int i = 0; i < count && p + 0x18 <= end; i++) {
            auto* h = reinterpret_cast<const uint32_t*>(p);
            const size_t len = 0x18 + size_t(h[1]);
            if (p + len > end) break;
            auto* d = reinterpret_cast<const float*>(p + 0x18);
            const size_t at = out.size();
            out.insert(out.end(), p, p + len);
            n++;
            if (h[0] < 0x10 && h[1] == 4) {
                const uint32_t v = *reinterpret_cast<const uint32_t*>(d);
                if (h[0] == 1) { st1 = v; seen1 = true; }
                if (h[0] == 2) { st2 = v; seen2 = true; }
                if (h[0] == 8) { st8 = v; seen8 = true; }
            } else if (h[0] == 7 && h[1] == 0x40) {
                model = d;
            } else if (h[0] >= 0x2000 && h[0] <= 0x2003 && h[2] && h[1] % h[2] == 0 && h[1] / h[2] >= 0x24 && IsSphere(h, model)) {
                const uint32_t stride = h[1] / h[2] / 4;
                auto* du = reinterpret_cast<uint32_t*>(out.data() + at + 0x18);
                // The vertex colour is white, the texture carries the blue: multiply towards the wheel colour and add
                // a little of it (the offset word) so the blue texels turn too. The hue drifts around the sphere.
                for (uint32_t v = 0; v < h[2]; v++) {
                    const float* fv = reinterpret_cast<const float*>(du + v * stride);
                    float r, g, b;
                    Hsv(hue + fv[0] / 1600.f + fv[1] / 2400.f, 0.8f, 1.f, &r, &g, &b);
                    const uint32_t c = du[v * stride + 8];
                    du[v * stride + 8] = (c & 0xFF000000u) | (Argb(0.f, 0.35f + 0.65f * r, 0.35f + 0.65f * g, 0.35f + 0.65f * b) & 0xFFFFFFu);
                    if (stride > 9) du[v * stride + 9] = Argb(0.f, 0.22f * r, 0.22f * g, 0.22f * b) & 0xFFFFFFu;
                }
                tinted++;
            }
            if (i == pl.after && !lightDone && seen1 && seen2 && seen8) {
                lightDone = true;
                const size_t before = out.size();
                State(out, 1, kAdd); State(out, 8, 2); State(out, 2, 0x30000);
                Beams(out, t, hue, lz);
                Spots(out, t, hue, lz);
                State(out, 1, st1); State(out, 8, st8); State(out, 2, st2);
                // count the entries put in (each 0x18 header + data)
                for (size_t q = before; q + 0x18 <= out.size();) { n++; q += 0x18 + reinterpret_cast<const uint32_t*>(out.data() + q)[1]; }
            }
            p += len;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}
bool Rewrite(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes, int& outCount) {
    (void)slot;
    if (!g_active || !g_enabled || !buf || bytes <= 0 || count <= 0) return false;
    const ULONGLONG now = GetTickCount64();
    const float t = float(double(now % 3600000ull) / 1000.0);
    const float hue = t / 24.f;   // the whole colour wheel in 24 s
    out.clear();
    out.reserve(size_t(bytes) + 8 * 1024);
    Plan pl;
    if (!PlanFrame(buf, bytes, count, pl)) return false;
    // the light's depth: halfway between the sphere's back and the backdrop (or just in front of the backdrop)
    float lz = -1.f;
    if (pl.after >= 0 && pl.bdNear <= 1.f) lz = pl.sphFar >= 0.f && pl.sphFar < pl.bdNear ? (pl.sphFar + pl.bdNear) / 2 : pl.bdNear - 1e-5f;
    Plan use = pl;
    if (lz < 0.f) use.after = -1;
    int n = 0, tinted = 0;
    bool lightDone = false;
    if (!Walk(buf, bytes, count, out, t, hue, use, lz, n, tinted, lightDone)) return false;
    static int logged = 0;
    if (logged < 2 && lightDone) {
        logged++;
        Logf("selfx: select frame: %d sphere draws tinted, light in after #%d at depth %.6f (backdrop nearest %.6f, sphere farthest %.6f)",
             tinted, pl.after, lz, pl.bdNear, pl.sphFar);
    }
    CheckDumpFlag(out.data(), int(out.size()), n, now);   // (the frame as sent)
    outBytes = int(out.size());
    outCount = n;
    return true;
}

}  // namespace selfx
