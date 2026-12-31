// See glassfx.h.
#include "glassfx.h"

#include <algorithm>
#include <cmath>

#include "overlay.h"

namespace glassfx {
namespace {

struct V3 { float x, y, z; };
struct Shard {
    V3 p, v;              // middle, speed per frame
    float q[4][2];        // corners round the middle (a triangle repeats its last one)
    V3 axis;              // spins round this
    float ang, spin;
    int age, life;
    bool landed;
};
constexpr int kMax = 220;
constexpr float kPersp = 1100.f;   // the eye's distance: pieces that come forward get bigger
Shard g_s[kMax];
int g_n = 0;
float g_floor = 0.f, g_size = 1.f;
uint32_t g_rgb = 0, g_seed = 1;

float Rnd() { g_seed = g_seed * 1664525u + 1013904223u; return float(g_seed >> 8) / 16777216.f; }
float Rnd(float a, float b) { return a + (b - a) * Rnd(); }

void Add(const float (*c)[2], int n, float mx, float my, float hw, float hh) {
    if (g_n >= kMax) return;
    Shard& s = g_s[g_n];
    float x = 0.f, y = 0.f;
    for (int i = 0; i < n; i++) { x += c[i][0] / n; y += c[i][1] / n; }
    for (int i = 0; i < 4; i++) { const int k = (std::min)(i, n - 1); s.q[i][0] = c[k][0] - x; s.q[i][1] = c[k][1] - y; }
    const float dx = (x - mx) / hw, dy = (y - my) / hh, g = sqrtf(g_size);
    s.p = {x, y, 0.f};
    s.v = {(dx * Rnd(5.f, 11.f) + Rnd(-1.5f, 1.5f)) * g, (dy * Rnd(3.f, 8.f) + Rnd(1.5f, 6.f)) * g, Rnd(-3.f, 9.f) * g};
    const float a = Rnd(0.f, 6.2832f), z = Rnd(-0.4f, 0.4f), r = sqrtf(1.f - z * z);
    s.axis = {cosf(a) * r, sinf(a) * r, z};
    s.ang = 0.f;
    s.spin = Rnd(0.09f, 0.26f) * (Rnd() < 0.5f ? -1.f : 1.f);
    s.age = 0;
    s.life = int(Rnd(46.f, 78.f));
    s.landed = false;
    g_n++;
}

V3 Turn(const V3& k, float a, const V3& v) {   // v round the axis k
    const float c = cosf(a), s = sinf(a), d = (k.x * v.x + k.y * v.y + k.z * v.z) * (1.f - c);
    return {v.x * c + (k.y * v.z - k.z * v.y) * s + k.x * d, v.y * c + (k.z * v.x - k.x * v.z) * s + k.y * d,
            v.z * c + (k.x * v.y - k.y * v.x) * s + k.z * d};
}

uint32_t Mix(uint32_t rgb, float white, float alpha) {   // white < 0 = towards black
    uint32_t o = uint32_t((std::max)(0.f, (std::min)(1.f, alpha)) * 255.f) << 24;
    for (int s = 0; s < 24; s += 8) {
        const float c = float(rgb >> s & 255);
        o |= uint32_t(white >= 0.f ? c + (255.f - c) * (std::min)(1.f, white) : c * (1.f + white)) << s;
    }
    return o;
}

}  // namespace

void Clear() { g_n = 0; }
int Count() { return g_n; }

void Burst(const float* rects, int n, float floorY, float size, uint32_t rgb) {
    g_n = 0;
    if (n <= 0) return;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < n; i++) {
        const float* r = rects + i * 4;
        x0 = (std::min)(x0, r[0]); y0 = (std::min)(y0, r[1]); x1 = (std::max)(x1, r[2]); y1 = (std::max)(y1, r[3]);
    }
    if (x1 - x0 < 4.f || y1 - y0 < 4.f) return;
    g_floor = floorY; g_size = size; g_rgb = rgb;
    g_seed = g_seed * 7919u + 17u;
    auto in = [&](float x, float y) {
        for (int i = 0; i < n; i++) { const float* r = rects + i * 4; if (x >= r[0] && x <= r[2] && y >= r[1] && y <= r[3]) return true; }
        return false;
    };
    // A grid whose crossings are pushed about: neighbours share their corners, so the pane is whole before it bursts.
    constexpr int kC = 16, kR = 16;
    const float step = (std::max)((std::min)(27.f * size, (std::max)(x1 - x0, y1 - y0) / 8.f), (std::max)(   // (a small hero, like a giant Servbot, still breaks into many)
                                  (x1 - x0) / (kC - 1), (y1 - y0) / (kR - 1)));
    const int nc = (std::min)(kC - 1, int(ceilf((x1 - x0) / step)) + 1), nr = (std::min)(kR - 1, int(ceilf((y1 - y0) / step)) + 1);
    const float ox = (x0 + x1 - nc * step) / 2.f, oy = (y0 + y1 - nr * step) / 2.f;
    static float node[kR][kC][2];
    for (int r = 0; r <= nr; r++)
        for (int c = 0; c <= nc; c++) {
            node[r][c][0] = ox + (c + Rnd(-0.34f, 0.34f)) * step;
            node[r][c][1] = oy + (r + Rnd(-0.34f, 0.34f)) * step;
        }
    const float mx = (x0 + x1) / 2.f, my = (y0 + y1) / 2.f, hw = (x1 - x0) / 2.f, hh = (y1 - y0) / 2.f;
    for (int r = 0; r < nr; r++)
        for (int c = 0; c < nc; c++) {
            const float* a[4] = {node[r + 1][c], node[r + 1][c + 1], node[r][c + 1], node[r][c]};
            const float cx = (a[0][0] + a[1][0] + a[2][0] + a[3][0]) / 4.f, cy = (a[0][1] + a[1][1] + a[2][1] + a[3][1]) / 4.f;
            int hit = in(cx, cy) ? 2 : 0;
            for (const float* k : a) hit += in((k[0] + cx) / 2.f, (k[1] + cy) / 2.f) ? 1 : 0;
            if (hit < 3) continue;
            if (Rnd() < 0.25f) {
                const float q[4][2] = {{a[0][0], a[0][1]}, {a[1][0], a[1][1]}, {a[2][0], a[2][1]}, {a[3][0], a[3][1]}};
                Add(q, 4, mx, my, hw, hh);
                continue;
            }
            const int k = Rnd() < 0.5f ? 0 : 1;   // cut from corner to corner
            for (int h = 0; h < 2; h++) {
                const int i0 = k + h * 2, i1 = (i0 + 1) & 3, i2 = (i0 + 2) & 3;
                const float q[3][2] = {{a[i0 & 3][0], a[i0 & 3][1]}, {a[i1][0], a[i1][1]}, {a[i2][0], a[i2][1]}};
                Add(q, 3, mx, my, hw, hh);
            }
        }
}

void Step() {
    const float grav = 0.42f * sqrtf(g_size);
    int w = 0;
    for (int i = 0; i < g_n; i++) {
        Shard s = g_s[i];
        if (++s.age >= s.life) continue;
        s.v.y -= grav;
        s.v.x *= 0.985f; s.v.z *= 0.985f;
        s.p.x += s.v.x; s.p.y += s.v.y; s.p.z = (std::min)(s.p.z + s.v.z, kPersp * 0.45f);
        s.ang += s.spin;
        if (s.p.y < g_floor && s.v.y < 0.f) {   // on the floor: one small bounce
            s.p.y = g_floor;
            s.v.y *= s.landed ? 0.f : -0.32f;
            s.v.x *= 0.55f; s.v.z *= 0.4f; s.spin *= 0.6f;
            if (!s.landed) s.life = (std::min)(s.life, s.age + 26);
            s.landed = true;
        }
        g_s[w++] = s;
    }
    g_n = w;
}

void Draw(const View& v) {
    for (int i = 0; i < g_n; i++) {
        const Shard& s = g_s[i];
        const V3 nrm = Turn(s.axis, s.ang, {0.f, 0.f, 1.f});
        float f[4][2], b[4][2];
        const float thick = 3.2f * g_size;
        for (int k = 0; k < 4; k++) {
            const V3 r = Turn(s.axis, s.ang, {s.q[k][0], s.q[k][1], 0.f});
            for (int side = 0; side < 2; side++) {   // the near and the far face
                const float t = side ? -thick * (nrm.z < 0.f ? -1.f : 1.f) : 0.f;
                const float z = s.p.z + r.z + nrm.z * t, m = kPersp / (std::max)(200.f, kPersp - z);
                float* o = side ? b[k] : f[k];
                o[0] = (s.p.x + (r.x + nrm.x * t) * m - v.camX) * v.kx;
                o[1] = (s.p.y + (r.y + nrm.y * t) * m - v.camY) * v.ky + v.by;
            }
        }
        const float left = float(s.life - s.age) / 16.f, fade = (std::min)(1.f, left), edgeOn = 1.f - fabsf(nrm.z);
        // light from the upper left, in front: a piece flares when it turns through it
        const float d = fabsf(nrm.x * -0.42f + nrm.y * 0.55f + nrm.z * 0.72f), glint = powf(d, 26.f);
        const float back[8] = {b[0][0], b[0][1], b[1][0], b[1][1], b[2][0], b[2][1], b[3][0], b[3][1]};
        const float front[8] = {f[0][0], f[0][1], f[1][0], f[1][1], f[2][0], f[2][1], f[3][0], f[3][1]};
        overlay::Quad4(back, Mix(g_rgb, -0.45f, 0.45f * fade));
        overlay::Quad4(front, Mix(g_rgb, 0.22f + 0.78f * glint, (0.34f + 0.22f * edgeOn + 0.6f * glint) * fade));
        // bright rims, 1.6 px
        for (int k = 0; k < 4; k++) {
            const float *p = f[k], *q = f[(k + 1) & 3];
            const float dx = (q[0] - p[0]) * 772.f, dy = (q[1] - p[1]) * 540.f, l = sqrtf(dx * dx + dy * dy);
            if (l < 1.f) continue;
            const float w = 0.8f, ox = -dy / l * w / 772.f, oy = dx / l * w / 540.f;
            const float e[8] = {p[0] + ox, p[1] + oy, q[0] + ox, q[1] + oy, q[0] - ox, q[1] - oy, p[0] - ox, p[1] - oy};
            overlay::Quad4(e, Mix(g_rgb, 0.8f, (k & 1 ? 0.55f : 0.9f) * fade));
        }
    }
}

}  // namespace glassfx
