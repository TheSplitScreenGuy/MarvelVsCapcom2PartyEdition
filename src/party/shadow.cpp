// Sprite-shaped character shadows - see shadow.h.
#define NOMINMAX
#include "shadow.h"
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <share.h>
#include <string>
#include "atmos.h"
#include "customstage.h"
#include "game.h"
#include "hyperbg.h"
#include "logdir.h"

namespace shadow {
namespace {

void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[300];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}

volatile LONG g_sprite = 1;
volatile LONG g_debug = 0;     // Ctrl+F8: 1 plain copies shifted right, 2 opaque black, 3 translucent colour
volatile LONG g_dumpReq = 0;   // Shift+F8: dump the next rewritten frame (logs\cmds_shadow.txt)

void DumpOut(const uint8_t* p, int n, const uint8_t* end,
             const wchar_t* path = nullptr) {   // (nullptr: <logs>\cmds_shadow.txt)
    wchar_t defPath[MAX_PATH];
    if (!path) { swprintf_s(defPath, L"%s\\cmds_shadow.txt", partylog::Dir().c_str()); path = defPath; }
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"w") || !f) return;
    __try {
        for (int i = 0; i < n && p + 0x18 <= end; i++) {
            auto* h = reinterpret_cast<const uint32_t*>(p);
            fprintf(f, "#%d kind=%X size=%X count=%u tex=%X p6=%X p7=%X\n", i, h[0], h[1], h[2], h[3], h[4], h[5]);
            bool dump = h[0] < 0x100 || h[0] == 0x4000 || (h[0] >= 0x2000 && h[0] <= 0x2003 && (h[3] & 0xFFFF) == 0xC67) ||
                        ((h[0] == 0x2001 || h[0] == 0x2003) && (h[3] >> 16));
            if (dump) {
                auto* d = reinterpret_cast<const float*>(p + 0x18);
                auto* du = reinterpret_cast<const uint32_t*>(p + 0x18);
                uint32_t words = h[1] / 4, stride = h[2] && h[0] >= 0x100 ? h[1] / h[2] / 4 : words;
                for (uint32_t w = 0; w < words && w < 64; w++) {
                    if (w % stride == 0) fprintf(f, "   ");
                    float a = d[w] < 0 ? -d[w] : d[w];
                    if (du[w] == 0 || (a > 1e-4f && a < 1e5f)) fprintf(f, " %.4g", d[w]); else fprintf(f, " %08X", du[w]);
                    if (w % stride == stride - 1) fprintf(f, "\n");
                }
            }
            p += 0x18 + h[1];
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(f, "!! exception\n");
    }
    fclose(f);
}

// ---- Stage geometry dump (Shift+F8): logs\stage_XX.obj + logs\stage_XX.txt ---------------------------------
// Every 3D prim (0x2000..0x2003, stride from size / count) of the frame, transformed by the latest kind-7
// model matrix (row vectors, rows r0 r1 r2 t) into world space, one OBJ group per entry, material = texture.
volatile LONG g_geoReq = 0;
volatile LONG g_geoN = 1;   // a burst ("sburstN", 2026-12-10: spin rates): N frames in a row, csv files _verts_bK.csv
void DumpGeo(const uint8_t* buf, int bytes, int count, int burst = -1) {
    int stage = -1;
    __try {
        uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (st) stage = *reinterpret_cast<uint8_t*>(st + 0x6D04);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    wchar_t pobj[MAX_PATH], ptxt[MAX_PATH];
    swprintf_s(pobj, L"%s\\stage_%02X.obj", partylog::Dir().c_str(), stage & 0xFF);
    swprintf_s(ptxt, L"%s\\stage_%02X.txt", partylog::Dir().c_str(), stage & 0xFF);
    FILE *fo = nullptr, *ft = nullptr;
    if (_wfopen_s(&fo, pobj, L"w") || !fo) return;
    if (_wfopen_s(&ft, ptxt, L"w") || !ft) { fclose(fo); return; }
    // Every vertex with its colour, in model-local and world space (stage_XX_verts.csv).
    wchar_t pcsv[MAX_PATH];
    if (burst >= 0) swprintf_s(pcsv, L"%s\\stage_%02X_verts_b%d.csv", partylog::Dir().c_str(), stage & 0xFF, burst);
    else swprintf_s(pcsv, L"%s\\stage_%02X_verts.csv", partylog::Dir().c_str(), stage & 0xFF);
    FILE* fc = nullptr;
    if (_wfopen_s(&fc, pcsv, L"w") || !fc) fc = nullptr;
    if (fc) fprintf(fc, "entry,phase,model,kind,tex,v,lx,ly,lz,wx,wy,wz,u,vv,col\n");
    fprintf(ft, "stage %02X, %d commands, %d bytes\n", stage, count, bytes);
    fprintf(ft, "# entry phase kind tex p6 p7 count stride | world AABB min .. max | first vertex raw (x y z nx ny nz u v col off)\n");
    int vbase = 1;
    __try {
        float M[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        int phase = 0, modelNo = 0;
        uint32_t p = 0;
        for (int i = 0; i < count; i++) {
            if (p + 0x18 > uint32_t(bytes)) break;
            auto* h = reinterpret_cast<const uint32_t*>(buf + p);
            uint32_t kind = h[0], size = h[1], cnt = h[2], tex = h[3];
            if (p + 0x18 + size > uint32_t(bytes)) break;
            auto* d = reinterpret_cast<const float*>(buf + p + 0x18);
            auto* du = reinterpret_cast<const uint32_t*>(buf + p + 0x18);
            if (kind == 4 && size == 0x80) {
                if (d[0] > 0.99f && d[0] < 1.01f) phase = phase == 0 ? 1 : phase == 2 ? 3 : phase;
                else { if (phase == 1) phase = 2; else if (phase >= 3) phase = 4; }
                fprintf(ft, "#%d phase %d PROJ", i, phase);
                for (int k = 0; k < 32; k++) fprintf(ft, " %.4g", d[k]);
                fprintf(ft, "\n");
            } else if (kind == 7 && size == 0x40) {
                memcpy(M, d, sizeof(M));
                modelNo++;
                fprintf(ft, "#%d phase %d MODEL %d", i, phase, modelNo);
                for (int k = 0; k < 16; k++) fprintf(ft, " %.4g", d[k]);
                fprintf(ft, "\n");
            } else if (kind < 0x100 && size == 4) {
                fprintf(ft, "#%d phase %d state %X = %08X\n", i, phase, kind, du[0]);
            } else if (kind >= 0x2000 && kind <= 0x2003 && cnt && size % cnt == 0 && size / cnt >= 0x20) {
                uint32_t stride = size / cnt;
                float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
                fprintf(fo, "g e%d_k%X_t%X\nusemtl t%X_p%X\n", i, kind, tex, tex & 0xFFFF, tex >> 16);
                for (uint32_t v = 0; v < cnt; v++) {
                    auto* q = reinterpret_cast<const float*>(buf + p + 0x18 + v * stride);
                    float w[3];
                    for (int j = 0; j < 3; j++) w[j] = q[0] * M[j] + q[1] * M[4 + j] + q[2] * M[8 + j] + M[12 + j];
                    for (int j = 0; j < 3; j++) { if (w[j] < mn[j]) mn[j] = w[j]; if (w[j] > mx[j]) mx[j] = w[j]; }
                    fprintf(fo, "v %.3f %.3f %.3f\nvt %.5f %.5f\n", w[0], w[1], w[2], q[6], q[7]);
                    if (fc)
                        fprintf(fc, "%d,%d,%d,%X,%X,%u,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.5f,%.5f,%08X\n", i, phase, modelNo, kind, tex, v,
                                q[0], q[1], q[2], w[0], w[1], w[2], q[6], q[7], reinterpret_cast<const uint32_t*>(q)[8]);
                }
                // 0x2000 = 4-vertex strip (like 0x4000); others written as strips too (topology checked by eye)
                for (uint32_t v = 0; v + 2 < cnt; v++) {
                    int a = vbase + v, b = vbase + v + 1, c = vbase + v + 2;
                    if (v & 1) fprintf(fo, "f %d/%d %d/%d %d/%d\n", b, b, a, a, c, c);
                    else fprintf(fo, "f %d/%d %d/%d %d/%d\n", a, a, b, b, c, c);
                }
                vbase += cnt;
                auto* q0 = reinterpret_cast<const float*>(buf + p + 0x18);
                auto* u0 = reinterpret_cast<const uint32_t*>(buf + p + 0x18);
                fprintf(ft, "#%d phase %d prim %X tex %X p6 %X p7 %X n %u stride %u model %d | %.1f %.1f %.1f .. %.1f %.1f %.1f | %.3g %.3g %.3g %.3g %.3g %.3g %.4g %.4g %08X %08X\n",
                        i, phase, kind, tex, h[4], h[5], cnt, stride, modelNo, mn[0], mn[1], mn[2], mx[0], mx[1], mx[2],
                        q0[0], q0[1], q0[2], q0[3], q0[4], q0[5], q0[6], q0[7], u0[8], stride >= 40 ? u0[9] : 0);
            } else {
                fprintf(ft, "#%d phase %d kind %X size %X count %u tex %X p6 %X p7 %X\n", i, phase, kind, size, cnt, tex, h[4], h[5]);
            }
            p += 0x18 + size;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(ft, "!! exception\n");
    }
    fclose(fo);
    fclose(ft);
    if (fc) fclose(fc);
    Logf("shadow: stage geometry dump -> logs\\stage_%02X.obj / .txt", stage & 0xFF);
}

// ---- Stage motion log (Ctrl+Shift+F8): logs\motion_XX.csv ---------------------------------------------------
// Every 2nd drawn frame for kMotionFrames frames: per kind-7 model group of the stage (phase 0) its ordinal,
// matrix (16 floats), first prim's texture / kind, vertex count of the group, and the world positions of the
// group's first two vertices (motion baked into the vertices shows up there even with identity matrices).
volatile LONG g_motionReq = 0;
constexpr int kMotionFrames = 7200;
volatile LONG g_motionLen = kMotionFrames;   // frames to log ("smotion <seconds>": Glacier's course is over 2 minutes)
int g_motionLeft = 0, g_motionFrame = 0;
FILE* g_motionFile = nullptr;
void LogMotion(const uint8_t* buf, int bytes, int count) {
    if (InterlockedExchange(&g_motionReq, 0)) {
        if (g_motionFile) fclose(g_motionFile);
        g_motionFile = nullptr;
        int stage = -1;
        __try {
            uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
            if (st) stage = *reinterpret_cast<uint8_t*>(st + 0x6D04);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        wchar_t p[MAX_PATH];
        swprintf_s(p, L"%s\\motion_%02X.csv", partylog::Dir().c_str(), stage & 0xFF);
        g_motionFile = _wfsopen(p, L"w", _SH_DENYNO);   // readable while it records
        if (!g_motionFile) return;
        fprintf(g_motionFile, "frame,tick,model,kind,tex,verts,m0,m1,m2,m3,m4,m5,m6,m7,m8,m9,m10,m11,m12,m13,m14,m15,ax,ay,az,bx,by,bz\n");
        g_motionLeft = int(g_motionLen);
        g_motionFrame = 0;
        Logf("shadow: stage motion log started -> logs\\motion_%02X.csv (%d frames)", stage & 0xFF, g_motionLeft);
    }
    if (!g_motionFile || g_motionLeft <= 0) return;
    g_motionLeft--;
    int fr = g_motionFrame++;
    if (fr & 1) return;
    if (fr % 600 == 0) fflush(g_motionFile);
    __try {
        float M[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        int phase = 0, model = 0, verts = 0, nv = 0;
        uint32_t fkind = 0, ftex = 0;
        float pts[6] = {};
        auto flush = [&]() {
            if (!model || !verts) return;
            fprintf(g_motionFile, "%d,%lu,%d,%X,%X,%d", fr, GetTickCount(), model, fkind, ftex, verts);
            for (int k = 0; k < 16; k++) fprintf(g_motionFile, ",%.4f", M[k]);
            for (int k = 0; k < 6; k++) fprintf(g_motionFile, ",%.2f", pts[k]);
            fprintf(g_motionFile, "\n");
        };
        uint32_t p = 0;
        for (int i = 0; i < count && phase == 0; i++) {
            if (p + 0x18 > uint32_t(bytes)) break;
            auto* h = reinterpret_cast<const uint32_t*>(buf + p);
            uint32_t kind = h[0], size = h[1], cnt = h[2];
            if (p + 0x18 + size > uint32_t(bytes)) break;
            auto* d = reinterpret_cast<const float*>(buf + p + 0x18);
            if (kind == 4 && size == 0x80 && d[0] > 0.99f && d[0] < 1.01f) { phase = 1; break; }
            if (kind == 7 && size == 0x40) {
                flush();
                memcpy(M, d, sizeof(M));
                model++; verts = 0; nv = 0; fkind = 0; ftex = 0;
            } else if (kind >= 0x2000 && kind <= 0x2003 && cnt && size == cnt * 40) {
                if (!verts) { fkind = kind; ftex = h[3]; }
                for (uint32_t v = 0; v < cnt && nv < 2; v++, nv++) {
                    const float* q = d + v * 10;
                    for (int j = 0; j < 3; j++) pts[nv * 3 + j] = q[0] * M[j] + q[1] * M[4 + j] + q[2] * M[8 + j] + M[12 + j];
                }
                verts += cnt;
            }
            p += 0x18 + size;
        }
        flush();
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (g_motionLeft <= 0) {
        fclose(g_motionFile);
        g_motionFile = nullptr;
        Logf("shadow: stage motion log done");
    }
}

// ---- Look -------------------------------------------------------------------------------------------------
// Light: high up, in front of the fighters and a little to the left, so a standing fighter's shadow lies
// back onto the floor (up the screen, flattened) and leans to the right. Values in world units per world
// unit of height above the feet (converted to NDC with the frame's own projection).
constexpr float kFlat  = 0.30f;   // shadow length on screen per unit of height (vertical squash)
constexpr float kShear = 0.55f;   // sideways lean per unit of height (to the right)
constexpr float kAlpha = 0.55f;   // opacity on the ground
constexpr float kFadeH = 280.f;   // height (world units) over which the shadow shrinks / fades
constexpr float kShrink = 0.45f;  // size lost at kFadeH and above
constexpr float kFade  = 0.80f;   // opacity lost at kFadeH and above

// Style 2 (projected onto the stage): a directional light. L = direction the light travels in world space
// (x right, y up, z towards the camera): down, away from the camera (-z) and a little to the right, so a
// shadow falls back onto the floor and leans right like the flat style. Every stage triangle behind the
// fighters' plane (z <= 0) and not far below their floor receives the part of the sprite that hides it
// from the light.
float kLx = 0.8f, kLy = -1.0f, kLz = -1.8f;
// A custom stage's own light this frame (customstage::ShadowNow, set per frame in Rewrite; TheSplitScreenGuy 2026-12-07: on Ashen
// Crown the great tree behind the fighters is the light, so their shadows come towards the camera): g_csOn, its
// travel direction and a darkness factor (both styles).
bool g_csOn = false; float g_csL[3] = {}; float g_csDark = 1.f;
// ... and its walls with a painted floor seam (customstage::WallsNow: z, seam y, x0, x1): such a wall casts / takes the
// shadows as if it stood where the camera ray through the seam meets the floor (TheSplitScreenGuy 2026-12-12, The Deep: "the shadow on
// the floor should stretch to the one on the wall, pixel perfect") - the same place on screen, so the bend is on the seam
// (2026-12-13: "auto" seams and see-through parts - customstage::ShadowWall: the wall's solid pixels as rectangles, each
// standing at its own column's seam; floor receivers are cut along the seam steps: "the floor is the highest, until it
// gets to the wall, then the wall is")
int g_nWall = 0; customstage::ShadowWall g_wall[8];
// per frame, world units: a wall's x span, and its seam steps sorted by x (xa, xb, ys; columns with pixels only)
struct WStep { float xa, xb, ys; };
float g_wSpan[8][2]; int g_wStepAt[9]; WStep g_wStep[4096];
float kBias = 2.5f;     // decal vertices pulled this far towards the camera (no z-fighting)
float kBelow = 40.f;    // receivers lower than the fighter's floor by more than this get nothing
float kAlpha3 = 0.65f;  // opacity (stage style)
// Moving stages (river raft 0x10 / glacier 0x07, same river course in the same scenery-local space): the sun
// in scenery-local space, from the raft's baked cliff shadows on the water (texture 0xC15 bands: dark from the
// left bank, fading at the right one, ~7500 wide below ~4500 high cliffs = ~31 deg up; light travelling
// left -> right near the raft at the dump moment). party.ini [gfx] shadowFollow: 0 off (the static light),
// 1 the sun turns with the scenery, 2 the same but mirrored to always fall behind the fighters.
const float kSunLocal[3] = {0.007f, -0.531f, -0.850f};
volatile LONG g_follow = 1;
int g_dbgSun = 0;
struct { float x, y, z; } g_dbgL;
// Tuning (debug): logs\shadow_tune.txt "lx ly lz alpha bias below", re-read every 60 rewrites if present.
void ReadTune() {
    static int n = 0;
    if (n++ % 60) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, partylog::Path(L"shadow_tune.txt").c_str(), L"r") || !f) return;
    float v[6];
    if (fscanf_s(f, "%f %f %f %f %f %f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6 && v[2] < -0.05f && v[1] < -0.05f) {
        kLx = v[0]; kLy = v[1]; kLz = v[2]; kAlpha3 = v[3]; kBias = v[4]; kBelow = v[5];
    }
    fclose(f);
}
volatile LONG g_style = 2;        // 1 flat (screen space, behind the sprites), 2 projected onto the stage

// ---- Fighter snapshots (game thread -> draw thread) --------------------------------------------------------
struct Fighter {
    uint8_t pal;          // palette of its body tiles (bank + 1)
    int rec;              // its character record (0..5)
    float x, y, floor;    // world x, height, floor height
};
struct Snap {
    bool valid = false;
    int n = 0;
    int stage = -1;       // S+0x6D04
    bool hyperBg = false; // S+0x3D50 != 0: a hyper background replaces the stage (atmos.cpp)
    Fighter f[6];
};
volatile LONG g_secondary = 100;   // secondary shadows from the special-move lights: darkness %, 0 = off
int g_dbgSecondary = 0;
volatile LONG g_bypass = 0;   // Insert key: the vanilla look (not saved)
bool g_buildLive = false;   // Build3D is working on the live frame (the effect lights belong to it)
Snap g_snap[4];
volatile LONG g_measureTops = 0;   // Team Play arrows want the sprite tops (MeasureTops)
SRWLOCK g_snapLock = SRWLOCK_INIT;

bool ReadFighters(Snap& s) {
    s.n = 0;
    __try {
        uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (!st) return false;
        s.stage = *reinterpret_cast<uint8_t*>(st + 0x6D04);
        s.hyperBg = *reinterpret_cast<uint8_t*>(st + 0x3D50) != 0 && hyperbg::StageHidden();   // "no effect": stage stays
        for (int i = 0; i < 6; i++) {
            auto* r = reinterpret_cast<uint8_t*>(st + game::kCharRecBase + size_t(i) * game::kSideBlockStride);
            if (!r[0]) continue;   // not on screen
            Fighter& f = s.f[s.n];
            f.pal = static_cast<uint8_t>(r[0x172] + 1);
            f.rec = i;
            f.x = *reinterpret_cast<float*>(r + 0x50);
            f.y = *reinterpret_cast<float*>(r + 0x54);
            f.floor = *reinterpret_cast<float*>(r + 0x574);
            if (!std::isfinite(f.x) || !std::isfinite(f.y) || fabsf(f.x) > 1e5f || fabsf(f.y) > 1e5f) continue;
            if (!std::isfinite(f.floor) || fabsf(f.floor) > 2000.f) f.floor = 0.f;
            s.n++;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return s.n > 0;
}

// ---- Frame plan (draw thread only) -------------------------------------------------------------------------
constexpr int kMaxEntries = 16384, kMaxTiles = 4096;
struct Plan {
    int count = 0;
    uint32_t off[kMaxEntries];      // entry offsets
    uint8_t hide[kMaxEntries];      // 1 = the game's round shadow: collapse it
    int ins = -1;                   // insertion point (state commands before the first sprite tile)
    int first = -1;                 // first sprite tile
    int nTiles = 0;
    int tile[kMaxTiles];            // entry index of a fighter body tile
    uint8_t who[kMaxTiles];         // its fighter (snapshot index)
    float proj[32];                 // stage projection + view of the ground
    bool haveProj = false;
    float sproj[32];                // the sprites' flat projection (reflections map the floor line into it)
    bool haveSproj = false;
    // style 2
    int ins3d = -1;                 // end of the stage group (state commands before the first flat projection)
    int nRecv = 0;
    int recv[kMaxEntries];          // stage prims (0x2000 strips / 0x2001 lists, stride 40) = receivers
    uint32_t recvModel[kMaxEntries];  // offset of their kind-7 model matrix data (0 = identity)
    uint32_t scenery = 0;           // moving stages: offset of the scenery's model matrix (0 = none)
};
Plan g_plan;

// Flat (2D) projection: x scale 1 and no perspective term m[9] (the Hero Clash zoom can bring the stage's 3D
// projection to x scale ~1 near 2.5x; its m[9] = 0.41 / zoom stays non-zero).
// (no perspective term = flat; x scale only roughly 1: in some airship rain-phase frames the sprite projection's
// scale is off 1.0 - a screen shake? - and those frames lost their sprites, TheSplitScreenGuy 2026-11-26)
bool Flat(const float* d) { return d[0] > 0.5f && d[0] < 2.f && fabsf(d[9]) < 1e-3f; }

// World point -> NDC with a recorded projection (P = m[0..15], V = m[16..31], row vectors: v * V * P).
bool Project(const float* m, float x, float y, float z, float* nx, float* ny) {
    const float* P = m;
    const float* V = m + 16;
    float v[4] = {x, y, z, 1.f}, e[4], c[4];
    for (int j = 0; j < 4; j++) e[j] = v[0] * V[j] + v[1] * V[4 + j] + v[2] * V[8 + j] + v[3] * V[12 + j];
    for (int j = 0; j < 4; j++) c[j] = e[0] * P[j] + e[1] * P[4 + j] + e[2] * P[8 + j] + e[3] * P[12 + j];
    if (!(fabsf(c[3]) > 1e-6f)) return false;
    *nx = c[0] / c[3];
    *ny = c[1] / c[3];
    return std::isfinite(*nx) && std::isfinite(*ny);
}

// Finds the round shadows, the stage camera, the first sprite tile and the fighters' body tiles.
// Frame phases as in ZoomFrame (party.cpp): 0 stage 3D, 1 first flat block (health bars), 2 3D again
// (stage extras, round shadows 0x2003 / C67 placed by a kind-7 model at ground level), 3 second flat block
// (sprite tiles), 4 3D after the sprites (sparks, dust).
bool PlanFrame(const uint8_t* buf, int bytes, int count, const Snap& s, Plan& pl) {
    if (count <= 0 || count > kMaxEntries) return false;
    pl.count = count; pl.ins = -1; pl.first = -1; pl.nTiles = 0; pl.haveProj = false; pl.haveSproj = false;
    pl.ins3d = -1; pl.nRecv = 0; pl.scenery = 0;
    // River raft (0x10) / glacier (0x07): the river scenery (models 13.. / 11..) is placed by one shared
    // matrix that turns through the loop; it is the most used non-identity matrix of the stage group.
    const bool moving = s.stage == 0x10 || s.stage == 0x07;
    uint32_t matOff[64];
    int matCnt[64], nMat = 0;
    __try {
        int phase = 0;
        uint32_t curModel = 0;
        const float* lastProj = nullptr;    // latest 3D projection
        const float* stageProj = nullptr;   // first stage projection (fallback)
        const float* model = nullptr;       // latest kind-7 placement (phase 2)
        bool shadowProj = false;
        uint32_t p = 0;
        for (int i = 0; i < count; i++) {
            if (p + 0x18 > uint32_t(bytes)) return false;
            auto* h = reinterpret_cast<const uint32_t*>(buf + p);
            uint32_t kind = h[0], size = h[1], cnt = h[2], tex = h[3];
            if (p + 0x18 + size > uint32_t(bytes)) return false;
            pl.off[i] = p;
            pl.hide[i] = 0;
            auto* d = reinterpret_cast<const float*>(buf + p + 0x18);
            if (kind == 4 && size == 0x80) {
                model = nullptr;
                if (Flat(d) && phase == 0) {
                    int k = i;   // the stage group ends before this projection's state commands
                    while (k > 0) {
                        auto* hk = reinterpret_cast<const uint32_t*>(buf + pl.off[k - 1]);
                        if (hk[0] < 0x10 && hk[1] == 4) k--; else break;
                    }
                    pl.ins3d = k;
                }
                // (a flat block after phase 4 = sprites again: the airship's rain phase has frames P F P F P F with
                // the sprites in the third flat block - the vanilla round shadows flashed, TheSplitScreenGuy 2026-11-26)
                if (Flat(d)) phase = phase == 0 ? 1 : (phase == 2 || phase == 4) ? 3 : phase;
                else {
                    if (phase == 1) phase = 2;
                    else if (phase >= 3) phase = 4;
                    lastProj = d;
                    if (phase == 0 && !stageProj) stageProj = d;
                }
                // the sprites' flat projection (reflections). (2026-12-10: this line once sat between the if above and
                // its else - the phases ran ahead and the round shadows stayed vanilla)
                if (Flat(d) && phase == 3 && pl.first < 0) { memcpy(pl.sproj, d, sizeof(pl.sproj)); pl.haveSproj = true; }
            } else if (kind == 7 && size == 0x40) {
                model = phase == 2 ? d : nullptr;
                curModel = p + 0x18;
            } else if (phase == 0 && kind >= 0x2000 && kind <= 0x2003 && cnt >= 3 && size == cnt * 40) {
                // (a custom stage layer marked "no fighter shadows": customstage kNoShadow in the offset colour's alpha)
                // (kept when it is an occluder - kOccluder, 0x08 - for the cut below; its own pieces are skipped then)
                const uint32_t mk = reinterpret_cast<const uint32_t*>(buf + p + 0x18)[9] >> 24;
                if ((!(mk & 0x02) || (mk & 0x08)) && pl.nRecv < kMaxEntries) { pl.recv[pl.nRecv] = i; pl.recvModel[pl.nRecv] = curModel; pl.nRecv++; }
                if (moving && curModel) {   // count prims per distinct model matrix
                    int k = 0;
                    while (k < nMat && memcmp(buf + matOff[k], buf + curModel, 0x40) != 0) k++;
                    if (k == nMat && nMat < 64) { matOff[nMat] = curModel; matCnt[nMat] = 0; nMat++; }
                    if (k < nMat) matCnt[k]++;
                }
            } else if (kind == 0x2003 && phase == 2 && (tex & 0xFFFF) == 0xC67 && model &&
                       model[5] > 0.5f && model[5] < 1.5f && fabsf(model[13]) < (pl.nRecv ? 200.f : 1500.f)) {   // (was 60: round shadows at ty 60..110 - a jumping fighter's, the camera up - stayed vanilla, TheSplitScreenGuy 2026-12-10)
                pl.hide[i] = 1;   // a round ground shadow (y scale 1, at ground height)
                if (!shadowProj && lastProj) { memcpy(pl.proj, lastProj, sizeof(pl.proj)); shadowProj = true; }
            } else if (kind == 0x2003 && phase == 2 && (tex & 0xFFFF) == 0xC67) {
                static int s_miss = 0;   // diagnostics: a round shadow left visible
                if (++s_miss <= 20 || s_miss % 200 == 0)
                    Logf("shadow: round shadow kept (#%d): model %s y scale %.3f ty %.1f (misses %d)", i, model ? "yes" : "no",
                         model ? model[5] : 0.f, model ? model[13] : 0.f, s_miss);
            } else if (kind == 0x4000 && phase == 3 && (tex & 0xFFFF) >= 0x10 && (tex & 0xFFFF) < 0xF80) {
                if (pl.first < 0) {
                    pl.first = i;
                    int k = i;
                    while (k > 0) {   // the state commands right before it (blend, shading, ...)
                        auto* hk = reinterpret_cast<const uint32_t*>(buf + pl.off[k - 1]);
                        if (hk[0] < 0x10 && hk[1] == 4) k--; else break;
                    }
                    pl.ins = k;
                }
                uint8_t pal = static_cast<uint8_t>(tex >> 16);
                if (cnt == 4 && size == 4 * 0x1C && pl.nTiles < kMaxTiles) {
                    for (int f = 0; f < s.n; f++) {
                        if (s.f[f].pal != pal) continue;
                        pl.tile[pl.nTiles] = i;
                        pl.who[pl.nTiles] = static_cast<uint8_t>(f);
                        pl.nTiles++;
                        break;
                    }
                }
            }
            p += 0x18 + size;
        }
        if (!shadowProj && stageProj) { memcpy(pl.proj, stageProj, sizeof(pl.proj)); shadowProj = true; }
        int best = 0;
        for (int k = 0; k < nMat; k++) {
            auto* m = reinterpret_cast<const float*>(buf + matOff[k]);
            bool ident = fabsf(m[0] - 1.f) < 1e-4f && fabsf(m[2]) < 1e-4f && fabsf(m[8]) < 1e-4f;
            if (!ident && matCnt[k] > best) { best = matCnt[k]; pl.scenery = matOff[k]; }
        }
        pl.haveProj = shadowProj;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    if (g_style == 2) return pl.haveProj && pl.ins3d >= 0 && pl.nRecv > 0 && pl.nTiles > 0;
    return pl.haveProj && pl.ins >= 0 && pl.nTiles > 0;
}

struct Anchor { float gx, gy, fy, scale; uint32_t col; bool ok; };

// Writes the new command list; returns its byte size (0 = failed).
size_t Emit(const uint8_t* buf, int bytes, const Snap& s, const Plan& pl, uint8_t* out, size_t cap) {
    size_t w = 0;
    __try {
        auto entry = [&](int i) -> uint32_t {
            uint32_t end = i + 1 < pl.count ? pl.off[i + 1] : uint32_t(bytes);
            return end - pl.off[i];
        };
        // Per fighter: ground point, feet height on screen, size / opacity from the height off the floor.
        Anchor a[6] = {};
        // (a custom stage's light: lean / length from its direction, scaled so the usual light gives kShear / kFlat;
        // a light behind the fighters (z > 0 travel) lays the shadow down the screen, towards the camera)
        const float lyy = g_csOn ? std::max(0.2f, -g_csL[1]) : 1.f;
        const float shear = g_csOn ? kShear * (g_csL[0] / lyy) / 0.8f : kShear;
        const float flat = g_csOn ? kFlat * (-g_csL[2] / lyy) / 1.8f : kFlat;
        const float kx = shear * (pl.proj[0] / (fabsf(pl.proj[5]) > 1e-6f ? pl.proj[5] : 1.f));
        for (int f = 0; f < s.n; f++) {
            float gx, gy, fx, fy;
            const Fighter& fi = s.f[f];
            if (!Project(pl.proj, fi.x, fi.floor, 0.f, &gx, &gy) || !Project(pl.proj, fi.x, fi.y, 0.f, &fx, &fy)) continue;
            float h = fi.y - fi.floor;
            float t = h <= 0.f ? 0.f : h >= kFadeH ? 1.f : h / kFadeH;
            float alpha = std::min(1.f, kAlpha * (g_csOn ? g_csDark : 1.f) * (1.f - kFade * t));
            uint32_t al = static_cast<uint32_t>(alpha * 255.f + 0.5f);
            a[f] = {gx, gy, fy, 1.f - kShrink * t, al << 24, true};
        }
        // 1. everything before the sprites, the round shadows collapsed
        for (int i = 0; i < pl.ins; i++) {
            uint32_t n = entry(i);
            if (w + n > cap) return 0;
            memcpy(out + w, buf + pl.off[i], n);
            if (pl.hide[i]) {
                auto* hh = reinterpret_cast<uint32_t*>(out + w);
                if (hh[2] && hh[1] % hh[2] == 0) {
                    uint32_t stride = hh[1] / hh[2];
                    for (uint32_t v = 0; v < hh[2]; v++) {
                        auto* fv = reinterpret_cast<float*>(out + w + 0x18 + v * stride);
                        fv[0] = fv[1] = fv[2] = 0.f;
                    }
                }
            }
            w += n;
        }
        // 2. the first sprite's state commands, then every shadow tile
        for (int i = pl.ins; i < pl.first; i++) {
            uint32_t n = entry(i);
            if (w + n > cap) return 0;
            memcpy(out + w, buf + pl.off[i], n);
            w += n;
        }
        for (int t = 0; t < pl.nTiles; t++) {
            int i = pl.tile[t];
            const Anchor& an = a[pl.who[t]];
            uint32_t n = entry(i);
            if (w + n > cap) return 0;
            memcpy(out + w, buf + pl.off[i], n);
            auto* v = reinterpret_cast<float*>(out + w + 0x18);
            if (!an.ok) {
                for (int k = 0; k < 4; k++) { float* q = v + k * 7; q[0] = q[1] = q[2] = 0.f; }
            } else {
                for (int k = 0; k < 4; k++) {
                    float* q = v + k * 7;
                    float dx = q[0] - an.gx, dh = q[1] - an.fy;
                    uint32_t col = an.col;   // black, translucent
                    if (g_debug == 1) { q[0] += 0.25f; col = 0xFFFFFFFF; }   // plain copy, shifted right
                    else {
                        q[0] = an.gx + an.scale * (dx + dh * kx);
                        q[1] = an.gy + an.scale * (dh * flat);
                        if (g_debug == 2) col = 0xFF000000;        // opaque black
                        else if (g_debug == 3) col = 0x80FFFFFF;   // half-transparent, colours kept
                    }
                    reinterpret_cast<uint32_t*>(q)[5] = col;
                }
            }
            w += n;
        }
        // 3. the sprites and the rest
        for (int i = pl.ins; i < pl.count; i++) {
            uint32_t n = entry(i);
            if (w + n > cap) return 0;
            memcpy(out + w, buf + pl.off[i], n);
            w += n;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return w;
}

// ---- Style 2: shadows projected onto the stage geometry -----------------------------------------------------
// Sprite tiles are unprojected (exactly, through the stage camera) onto the fighters' plane z = 0. A stage
// triangle point R is shadowed by the plane point S = R - (R.z / L.z) L (directional light, so the map is
// affine). Per fighter and candidate triangle: clip the triangle to z <= 0 and y >= floor - kBelow, map it to
// the plane, then per tile clip it in the tile's own (a, b) parameter space ([0,1]^2, a along TL->TR, b along
// TL->BL) and lift the pieces back onto the triangle's plane: 3D triangles (prim 0x2001) textured with the
// tile, black, translucent, pulled kBias towards the camera, drawn right after the stage (depth tested, so
// props in front hide them).
struct V3 { float x, y, z; };
inline V3 Sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

struct TileGeo {
    int entry, who;
    float ox, oy, e1x, e1y, e2x, e2y, idet;   // plane coords: TL, TL->TR, TL->BL
    float u0, v0, du1, dv1, du2, dv2;
    float mnx, mny, mxx, mxy;
    uint32_t tex;
};
struct Cand { V3 n; float nd, nl; bool flat; float wz; int nv; V3 r[10]; float sx[10], sy[10]; float mnx, mny, mxx, mxy; };   // wz: a seamed wall's stand-in depth (NAN = none)

constexpr int kMaxCand = 8192;   // (was 1024: with the cull off, Hotfoot's far floor pieces filled it and real pieces were lost)
int g_dbgCand[6];
float g_dbgZp0, g_dbgZp1;
float g_dbgBox[6][4];
TileGeo g_tg[kMaxTiles];
Cand g_cand[kMaxCand];
std::vector<uint8_t> g_blk;
size_t g_blkBudget = SIZE_MAX;   // this frame's room for the shadow block (party.cpp, under the game's frame limit)
volatile LONG g_secCut = 0;      // secondary shadows left out for the budget (logged)
// Early culling (Deck 60 fps work, 2026-12-19: Club Hotfoot 6P Hero Clash ran 44 fps with the shadows ~4 ms):
// receivers / floor pieces whose shadow-source box can't touch a fighter's tiles are dropped before the clips.
// Only drops what the later box tests would drop too (same candidates). party.ini [debug] shadowCull=0 = off.
bool g_cull = true;
bool g_occMerge = true;    // [debug] shadowOccMerge=0: every over-the-floor layer copy cuts on its own (as before 2026-12-24)
bool g_cullCheck = false;   // [debug] shadowCullCheck=1: compare culled / unculled builds now and then (log)
// Live-slot sums since the last PerfDetail call (draw thread only, as the perf log)
double g_pfPlan = 0, g_pfBuild = 0, g_pfEmit = 0, g_pfRefl = 0;
long long g_pfCasts = 0, g_pfCand = 0, g_pfTris = 0, g_pfTriTest = 0, g_pfCullRecv = 0, g_pfCullTri = 0;
int g_pfFrames = 0;
double PfMs(const LARGE_INTEGER& a, const LARGE_INTEGER& b) {
    static LARGE_INTEGER qf = {};
    if (!qf.QuadPart) QueryPerformanceFrequency(&qf);
    return double(b.QuadPart - a.QuadPart) * 1000.0 / double(qf.QuadPart);
}

// A = V * P (row vectors); world (X, Y, 0) -> NDC (nx, ny) solved for X, Y.
bool Unproject(const double A[4][4], float nx, float ny, float zp, float* X, float* Y) {
    double c3 = A[3][3] + zp * A[2][3], c0 = A[3][0] + zp * A[2][0], c1 = A[3][1] + zp * A[2][1];
    double a11 = A[0][0] - nx * A[0][3], a12 = A[1][0] - nx * A[1][3], b1 = nx * c3 - c0;
    double a21 = A[0][1] - ny * A[0][3], a22 = A[1][1] - ny * A[1][3], b2 = ny * c3 - c1;
    double det = a11 * a22 - a12 * a21;
    if (fabs(det) < 1e-12) return false;
    *X = static_cast<float>((b1 * a22 - a12 * b2) / det);
    *Y = static_cast<float>((a11 * b2 - b1 * a21) / det);
    return std::isfinite(*X) && std::isfinite(*Y);
}

// Sutherland-Hodgman against f(v) >= 0 for 3D points.
template <class F> int Clip3(const V3* in, int n, V3* out, F f) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        V3 a = in[i], b = in[(i + 1) % n];
        float fa = f(a), fb = f(b);
        if (fa >= 0) out[m++] = a;
        if ((fa >= 0) != (fb >= 0)) {
            float t = fa / (fa - fb);
            out[m++] = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
        }
        if (m >= 14) break;
    }
    return m;
}
// Clips a 2D polygon (pa, pb) against lo <= coord <= hi on axis (0 = a, 1 = b).
int Clip2(const float* ia, const float* ib, int n, float* oa, float* ob, int axis, float lim, bool keepAbove) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        float ca = axis ? ib[i] : ia[i], cb = axis ? ib[j] : ia[j];
        float fa = keepAbove ? ca - lim : lim - ca, fb = keepAbove ? cb - lim : lim - cb;
        if (fa >= 0) { oa[m] = ia[i]; ob[m] = ib[i]; m++; }
        if ((fa >= 0) != (fb >= 0)) {
            float t = fa / (fa - fb);
            oa[m] = ia[i] + (ia[j] - ia[i]) * t;
            ob[m] = ib[i] + (ib[j] - ib[i]) * t;
            m++;
        }
        if (m >= 30) break;
    }
    return m;
}

// Builds the shadow block (state + projection + identity model + prims) into g_blk; returns its entry count.
int Build3D(const uint8_t* buf, const Snap& s, const Plan& pl, int& tris) {
    tris = 0;
    g_blk.clear();
    const float* P = pl.proj;
    const float* Vm = pl.proj + 16;
    double A[4][4];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) {
            double v = 0;
            for (int k = 0; k < 4; k++) v += double(Vm[r * 4 + k]) * P[k * 4 + c];
            A[r][c] = v;
        }
    // camera position: e = w * V = 0  ->  w = -t * R^-1 (rows 0..2 of V = R, row 3 = t)
    V3 cam = {0, 0, 1e4f};
    {
        double R[3][3], t[3] = {Vm[12], Vm[13], Vm[14]};
        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) R[r][c] = Vm[r * 4 + c];
        double det = R[0][0] * (R[1][1] * R[2][2] - R[1][2] * R[2][1]) - R[0][1] * (R[1][0] * R[2][2] - R[1][2] * R[2][0]) +
                     R[0][2] * (R[1][0] * R[2][1] - R[1][1] * R[2][0]);
        if (fabs(det) > 1e-9) {
            // solve w * R = -t  ->  R^T w^T = -t^T (Cramer)
            double M[3][3];
            for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) M[r][c] = R[c][r];
            double b[3] = {-t[0], -t[1], -t[2]};
            double dm = M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1]) - M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0]) +
                        M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0]);
            double w[3];
            for (int c = 0; c < 3; c++) {
                double T[3][3];
                for (int r = 0; r < 3; r++) for (int k = 0; k < 3; k++) T[r][k] = k == c ? b[r] : M[r][k];
                w[c] = (T[0][0] * (T[1][1] * T[2][2] - T[1][2] * T[2][1]) - T[0][1] * (T[1][0] * T[2][2] - T[1][2] * T[2][0]) +
                        T[0][2] * (T[1][0] * T[2][1] - T[1][1] * T[2][0])) / dm;
            }
            cam = {float(w[0]), float(w[1]), float(w[2])};
        }
    }
    // Light. Static: the fixed direction above. Following a moving stage (raft / glacier, pl.scenery set):
    // the sun is fixed in the scenery (kSunLocal, scenery-local space) and turns with it (row vectors:
    // world = local * R); "kept behind" mirrors it into the half away from the camera (z <= 0), so the
    // shadow swings smoothly and never falls in front of the fighters.
    V3 L = {kLx, kLy, kLz};
    // Airship (night): the moon, low on the left behind the ship (as its stage light, stagelight.cpp): shadows lean
    // further right and come out longer (TheSplitScreenGuy 2026-11-25: "rotate the shadow direction to match the moon's light")
    if (s.stage == 0x09) L = {1.35f, -0.7f, -1.0f};
    if (g_csOn) L = {g_csL[0], g_csL[1], g_csL[2]};
    g_dbgSun = 0;
    if (g_follow && pl.scenery) {
        const float* R = reinterpret_cast<const float*>(buf + pl.scenery);
        V3 w = {kSunLocal[0] * R[0] + kSunLocal[1] * R[4] + kSunLocal[2] * R[8],
                kSunLocal[0] * R[1] + kSunLocal[1] * R[5] + kSunLocal[2] * R[9],
                kSunLocal[0] * R[2] + kSunLocal[1] * R[6] + kSunLocal[2] * R[10]};
        float wl = sqrtf(Dot(w, w));
        if (wl > 0.5f && wl < 2.f && w.y < -0.05f * wl) {
            if (g_follow == 2 && w.z > 0.f) w.z = -w.z;
            L = w;
            g_dbgSun = 1;
        }
    }
    g_dbgL = {L.x, L.y, L.z};
    // Occluder plane per fighter: vertical, through O = (fighter x, 0, zp), facing the light horizontally
    // (no = unit horizontal light direction; the static light keeps the old z plane, no = (0, 0, -1)). Plane
    // coordinates: X = fighter x + (P - O) . tg (tg = horizontal tangent, (1, 0, 0) for the z plane), Y = P.y,
    // so the tiles' unprojected (X, Y) on z = zp keep their values. A receiver point R is shadowed by
    // S = R - s L, s = no . (R - O) / (no . L).
    V3 no = {0.f, 0.f, -1.f};
    if (g_dbgSun || g_csOn) {   // (a custom stage's light: the same card / limits as the river's sun)
        // v2 (TheSplitScreenGuy 2026-11-26, glacier: "the shadows still did not originate from her feet"): v1 turned the card to
        // face the sun (no = the light's horizontal direction). With the sun off to the side that squeezes the
        // sprite's width into depth round its centre, so the shadow started between the feet, not at them. Now the
        // card stays facing the camera, as with the static light (so every foot sits on the shadow's base), on the
        // side the light comes from; the light keeps at least a 1.1 share of depth against its sideways part so
        // the shadow doesn't collapse into a line along the card.
        const float sz = L.z > 0.f ? 1.f : -1.f;
        // (0.45 left a thin line on screen with the sun to the side - the floor's depth is squeezed by the low
        // camera; 1.1 throws it diagonally back from the feet with the sprite's shape)
        if (fabsf(L.z) < 1.1f * fabsf(L.x)) L.z = sz * 1.1f * fabsf(L.x);
        // (and not too low: a near-grazing sun stretched it into a faint sliver half the screen long)
        const float lh = sqrtf(L.x * L.x + L.z * L.z);
        const float minUp = g_csOn && !g_dbgSun ? 0.36f : 0.6f;   // (a custom stage's light may sit lower: ~20 deg, the editor's limit)
        if (-L.y < minUp * lh) L.y = -minUp * lh;
        no = {0.f, 0.f, sz};
        g_dbgL = {L.x, L.y, L.z};
    }

    // Per fighter: the sprites are drawn standing at the fighter's floor height (y = floor, z = 0), but the
    // stage's floor surface rarely passes exactly through there (airship -6.3 lower, carnival's floor is
    // uneven and partly higher, glacier's floor slopes and ends just before z = 0). The sprite plane is moved
    // to z = zp, the depth where the camera ray through the drawn feet first meets a floor-like stage
    // triangle, so the shadow starts exactly at the feet on screen whatever the floor does there.
    // The receivers in stage space, once per frame (perf, 2026-12-04 - TheSplitScreenGuy: the glacier "really slowed the game
    // down" on the Deck; each fighter's feet ray and cast transformed every receiver again, ~880 pieces on the
    // glacier, six times over in Hero Clash): g_rw = vertices (<= 4096 per receiver), g_rOff / g_rN, g_rBox = min xyz,
    // max xyz per receiver.
    static std::vector<V3> g_rw;
    static std::vector<uint32_t> g_rOff, g_rN;
    static std::vector<float> g_rBox;
    g_rw.clear(); g_rOff.resize(size_t(pl.nRecv)); g_rN.resize(size_t(pl.nRecv)); g_rBox.resize(size_t(pl.nRecv) * 6);
    for (int r = 0; r < pl.nRecv; r++) {
        const uint8_t* e = buf + pl.off[pl.recv[r]];
        auto* hh = reinterpret_cast<const uint32_t*>(e);
        const uint32_t cnt = hh[2] < 4096 ? hh[2] : 4096;   // (4096: a custom layer lit by moves is a grid of up to 3456)
        const float* M = pl.recvModel[r] ? reinterpret_cast<const float*>(buf + pl.recvModel[r]) : nullptr;
        g_rOff[size_t(r)] = uint32_t(g_rw.size()); g_rN[size_t(r)] = cnt;
        float* bx = &g_rBox[size_t(r) * 6];
        bx[0] = bx[1] = bx[2] = 1e30f; bx[3] = bx[4] = bx[5] = -1e30f;
        for (uint32_t v = 0; v < cnt; v++) {
            const float* q = reinterpret_cast<const float*>(e + 0x18 + v * 40);
            const V3 w = M ? V3{q[0] * M[0] + q[1] * M[4] + q[2] * M[8] + M[12], q[0] * M[1] + q[1] * M[5] + q[2] * M[9] + M[13],
                                q[0] * M[2] + q[1] * M[6] + q[2] * M[10] + M[14]}
                           : V3{q[0], q[1], q[2]};
            g_rw.push_back(w);
            bx[0] = std::min(bx[0], w.x); bx[1] = std::min(bx[1], w.y); bx[2] = std::min(bx[2], w.z);
            bx[3] = std::max(bx[3], w.x); bx[4] = std::max(bx[4], w.y); bx[5] = std::max(bx[5], w.z);
        }
    }
    // (cull, 2026-12-19 v2: per receiver, a box per run of kChunk triangles, so a cast skips whole runs - the Deck's
    // Hotfoot frames tested ~60 000 receiver triangles one by one)
    constexpr uint32_t kChunk = 32;
    static std::vector<float> g_cBox;
    static std::vector<uint32_t> g_cOff;
    g_cBox.clear(); g_cOff.resize(size_t(pl.nRecv) + 1);
    for (int r = 0; r < pl.nRecv; r++) {
        g_cOff[size_t(r)] = uint32_t(g_cBox.size() / 6);
        const uint32_t kind = reinterpret_cast<const uint32_t*>(buf + pl.off[pl.recv[r]])[0], cnt = g_rN[size_t(r)];
        if (cnt < 3) continue;
        const uint32_t ntri = (kind & 1) == 0 ? cnt - 2 : cnt / 3;
        const V3* w = &g_rw[g_rOff[size_t(r)]];
        for (uint32_t k0 = 0; k0 < ntri; k0 += kChunk) {
            const uint32_t k1 = std::min(ntri, k0 + kChunk);
            const uint32_t v0 = (kind & 1) == 0 ? k0 : 3 * k0, v1 = (kind & 1) == 0 ? k1 + 2 : 3 * k1;
            float b[6] = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
            for (uint32_t v = v0; v < v1 && v < cnt; v++) {
                b[0] = std::min(b[0], w[v].x); b[1] = std::min(b[1], w[v].y); b[2] = std::min(b[2], w[v].z);
                b[3] = std::max(b[3], w[v].x); b[4] = std::max(b[4], w[v].y); b[5] = std::max(b[5], w[v].z);
            }
            g_cBox.insert(g_cBox.end(), b, b + 6);
        }
    }
    g_cOff[size_t(pl.nRecv)] = uint32_t(g_cBox.size() / 6);
    // Custom stage layers drawn over the floor (customstage kOccluder): the stage's layers don't write depth, so a
    // shadow on the floor (or a farther layer) behind one would be drawn over it (TheSplitScreenGuy 2026-12-05: on a wall at depth
    // -1 the shadow lay flat like a floor shadow instead of against the wall). Each one hides what lies behind it
    // where the camera looks through its box; those parts of the receivers are cut away below.
    struct Occ { int r; float x0, x1, y1, z; int wall; };
    Occ occ[16];
    int nOcc = 0;
    for (int r = 0; r < pl.nRecv && nOcc < 16; r++) {
        const uint8_t* e = buf + pl.off[pl.recv[r]];
        if (!((reinterpret_cast<const uint32_t*>(e + 0x18)[9] >> 24) & 0x08)) continue;
        const float* bx = &g_rBox[size_t(r) * 6];
        if (bx[5] - bx[2] > 2.f || bx[5] >= cam.z - 10.f) continue;   // (upright layers only)
        int wl = -1;   // a seamed wall (g_wall) at its depth, overlapping it
        for (int i = 0; i < g_nWall && wl < 0; i++)
            if (fabsf(bx[5] - g_wall[i].z) < 1.5f && bx[3] >= g_wSpan[i][0] && bx[0] <= g_wSpan[i][1]) wl = i;
        occ[nOcc++] = {r, bx[0], bx[3], bx[4], bx[5], wl};
    }
    // Per receiver, the occluders that cut it (2026-12-24, Market Mall at 30-45 frames/s in Hero Clash: a repeated wall is
    // many copies side by side, plus smaller layers inside its box, and each one split every shadow piece again). Boxes at
    // the same depth, with the same rule against this receiver (zk) and the same top, that touch become one box; a box
    // inside another one at that depth hides nothing more and goes. The hidden area stays the same, in far fewer pieces.
    struct Occ2 { Occ o; float zk; };
    static std::vector<Occ2> effOcc;
    static std::vector<uint32_t> effOff;
    effOcc.clear(); effOff.resize(size_t(pl.nRecv) + 1);
    for (int r = 0; r < pl.nRecv; r++) {
        effOff[size_t(r)] = uint32_t(effOcc.size());
        const size_t b0 = effOcc.size();
        for (int o = 0; o < nOcc; o++) {
            if (occ[o].r == r) continue;
            // (same depth: an occluder drawn later covers this receiver too; one drawn earlier does not)
            effOcc.push_back({occ[o], occ[o].r > r ? occ[o].z + 0.5f : occ[o].z - 1.f});
        }
        if (!g_occMerge) continue;
        for (bool again = true; again;) {
            again = false;
            for (size_t i = b0; i < effOcc.size() && !again; i++)
                for (size_t j = b0; j < effOcc.size() && !again; j++) {
                    Occ2& A = effOcc[i]; const Occ2& B = effOcc[j];
                    if (i == j || A.o.wall >= 0 || B.o.wall >= 0 || fabsf(A.o.z - B.o.z) > 0.01f) continue;
                    const bool inside = A.zk >= B.zk && A.o.x0 <= B.o.x0 + 0.05f && A.o.x1 >= B.o.x1 - 0.05f && A.o.y1 >= B.o.y1 - 0.05f;
                    const bool touch = fabsf(A.zk - B.zk) < 0.01f && fabsf(A.o.y1 - B.o.y1) < 0.05f && A.o.x0 <= B.o.x1 + 0.5f && B.o.x0 <= A.o.x1 + 0.5f;
                    if (!inside && !touch) continue;
                    if (!inside) { A.o.x0 = std::min(A.o.x0, B.o.x0); A.o.x1 = std::max(A.o.x1, B.o.x1); A.o.y1 = std::max(A.o.y1, B.o.y1); }
                    effOcc.erase(effOcc.begin() + long(j));
                    again = true;
                }
        }
    }
    effOff[size_t(pl.nRecv)] = uint32_t(effOcc.size());
    float zp[6] = {}, gy[6], hx[6];
    for (int f = 0; f < 6; f++) { gy[f] = f < s.n ? s.f[f].floor : 0.f; hx[f] = f < s.n ? s.f[f].x : 0.f; }
    for (int f = 0; f < s.n && f < 6; f++) {
        const Fighter& fi = s.f[f];
        const V3 D = {fi.x - cam.x, fi.floor - cam.y, 0.f - cam.z};   // F = cam + 1 * D
        float best = 1e30f;
        V3 hit = {};
        for (int r = 0; r < pl.nRecv; r++) {
            const uint8_t* e = buf + pl.off[pl.recv[r]];
            auto* hh = reinterpret_cast<const uint32_t*>(e);
            uint32_t kind = hh[0], cnt = g_rN[size_t(r)];
            // (a hit needs |z| <= 400 and y within the floor's band: a receiver whose box misses that can't give one)
            const float* bx = &g_rBox[size_t(r) * 6];
            if (bx[5] < -400.f || bx[2] > 400.f || bx[4] < fi.floor - kBelow - 60.f || bx[1] > fi.floor + 80.f) continue;
            const V3* rw = &g_rw[g_rOff[size_t(r)]];
            uint32_t ntri = (kind & 1) == 0 ? cnt - 2 : cnt / 3;
            for (uint32_t k = 0; k < ntri; k++) {
                V3 p[3];
                for (int j = 0; j < 3; j++) {
                    uint32_t v = (kind & 1) == 0 ? k + j : 3 * k + j;
                    p[j] = rw[v];
                }
                V3 e1 = Sub(p[1], p[0]), e2 = Sub(p[2], p[0]);
                V3 n = Cross(e1, e2);
                float nlen = sqrtf(Dot(n, n));
                if (!(nlen > 1e-6f) || fabsf(n.y) < 0.6f * nlen) continue;   // floor-like only
                // Moller-Trumbore: cam + s D = p0 + u e1 + v e2
                V3 pv = Cross(D, e2);
                float det = Dot(e1, pv);
                if (fabsf(det) < 1e-9f) continue;
                float inv = 1.f / det;
                V3 tv = Sub(cam, p[0]);
                float u = Dot(tv, pv) * inv;
                if (u < 0.f || u > 1.f) continue;
                V3 qv = Cross(tv, e1);
                float v = Dot(D, qv) * inv;
                if (v < 0.f || u + v > 1.f) continue;
                float sh = Dot(e2, qv) * inv;
                if (!(sh > 0.3f) || sh >= best) continue;
                V3 h = {cam.x + sh * D.x, cam.y + sh * D.y, cam.z + sh * D.z};
                if (fabsf(h.z) > 400.f || h.y < fi.floor - kBelow - 60.f || h.y > fi.floor + 80.f) continue;
                best = sh;
                hit = h;
            }
        }
        if (best < 1e29f) { zp[f] = hit.z; gy[f] = hit.y; hx[f] = hit.x; }   // hx = the drawn feet on that plane
    }
    g_dbgZp0 = zp[0];
    g_dbgZp1 = zp[1];

    // Tiles in plane coordinates.
    int nt = 0;
    float fb[6][4];   // per fighter bbox
    bool fok[6] = {};
    for (int f = 0; f < 6; f++) { fb[f][0] = fb[f][1] = 1e30f; fb[f][2] = fb[f][3] = -1e30f; }
    for (int t = 0; t < pl.nTiles; t++) {
        const float* q = reinterpret_cast<const float*>(buf + pl.off[pl.tile[t]] + 0x18);
        float X[4], Y[4];
        bool ok = true;
        const float tz = zp[pl.who[t] < 6 ? pl.who[t] : 0];
        for (int k = 0; k < 4 && ok; k++) ok = Unproject(A, q[k * 7], q[k * 7 + 1], tz, &X[k], &Y[k]);
        if (!ok) continue;
        TileGeo& g = g_tg[nt];
        g.entry = pl.tile[t];
        g.who = pl.who[t];
        g.ox = X[0]; g.oy = Y[0];
        g.e1x = X[2] - X[0]; g.e1y = Y[2] - Y[0];   // TL -> TR
        g.e2x = X[1] - X[0]; g.e2y = Y[1] - Y[0];   // TL -> BL
        float det = g.e1x * g.e2y - g.e1y * g.e2x;
        if (fabsf(det) < 1e-6f) continue;
        g.idet = 1.f / det;
        g.u0 = q[3]; g.v0 = q[4];
        g.du1 = q[2 * 7 + 3] - q[3]; g.dv1 = q[2 * 7 + 4] - q[4];
        g.du2 = q[1 * 7 + 3] - q[3]; g.dv2 = q[1 * 7 + 4] - q[4];
        g.mnx = g.mny = 1e30f; g.mxx = g.mxy = -1e30f;
        for (int k = 0; k < 4; k++) {
            g.mnx = std::min(g.mnx, X[k]); g.mxx = std::max(g.mxx, X[k]);
            g.mny = std::min(g.mny, Y[k]); g.mxy = std::max(g.mxy, Y[k]);
        }
        g.tex = reinterpret_cast<const uint32_t*>(buf + pl.off[pl.tile[t]])[3];
        float* b = fb[g.who];
        b[0] = std::min(b[0], g.mnx); b[1] = std::min(b[1], g.mny);
        b[2] = std::max(b[2], g.mxx); b[3] = std::max(b[3], g.mxy);
        fok[g.who] = true;
        nt++;
    }

    auto put = [&](const void* p, size_t n) {
        size_t o = g_blk.size();
        g_blk.resize(o + n);
        memcpy(g_blk.data() + o, p, n);
    };
    auto state = [&](uint32_t kind, uint32_t v) {
        uint32_t h[7] = {kind, 4, 1, 0, 0, 0, v};
        put(h, sizeof(h));
    };
    int entries = 0;
    state(1, 0x32); state(8, 2);
    {
        uint32_t h[6] = {4, 0x80, 1, 0, 0, 0};
        put(h, sizeof(h)); put(pl.proj, 0x80);
        float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        uint32_t h7[6] = {7, 0x40, 1, 0, 0, 0};
        put(h7, sizeof(h7)); put(id, sizeof(id));
    }
    state(1, 0x32); state(2, g_debug == 1 ? 0x30000 : 0x20000); state(9, 2);
    entries = 7;

    for (int f = 0; f < 6; f++) g_dbgCand[f] = -1;
    // One fighter's shadow from light direction L (travel direction, y < 0), occluder plane normal no (horizontal,
    // no . L > 0), darkness x amul. Called for the stage light, then for the special-move lights (below).
    auto cast = [&](int f, V3 L, V3 no, float amul) {
        // (tangent pointing +x: a card facing +z (sun behind the fighters' side) mustn't mirror the sprite)
        const V3 tg = -no.z >= 0.f || fabsf(no.x) > 0.5f ? V3{-no.z, 0.f, no.x} : V3{no.z, 0.f, -no.x};
        const float noL = Dot(no, L);
        if (!(noL > 1e-4f)) return;
        const bool primary = amul >= 1.f;
        const Fighter& fi = s.f[f];
        float h = fi.y - fi.floor;
        float tt = h <= 0.f ? 0.f : h >= kFadeH ? 1.f : h / kFadeH;
        uint32_t al = static_cast<uint32_t>(std::min(1.f, kAlpha3 * amul * (g_csOn ? g_csDark : 1.f) * (1.f - kFade * tt)) * 255.f + 0.5f);
        uint32_t col = al << 24;
        if (g_debug == 2) col = 0xFF000000;
        else if (g_debug == 3) col = 0x80FFFFFF;
        else if (g_debug >= 4) col = 0xFFFF00FF;
        const float ylim = std::min(fi.floor, gy[f]) - kBelow;
        const float z0 = zp[f];   // this fighter's sprite plane (z = z0)
        const V3 O = {hx[f], 0.f, z0};   // pivot: the drawn feet (perspective moves them off fi.x when zp != 0)
        // plane coordinates of the point that shadows r (see "Occluder plane")
        auto plane = [&](V3 r, float* X, float* Y) {
            float sp = Dot(no, Sub(r, O)) / noL;
            V3 S = {r.x - sp * L.x, r.y - sp * L.y, r.z - sp * L.z};
            *X = O.x + Dot(Sub(S, O), tg);
            *Y = S.y;
        };
        auto side = [&](V3 r) { return Dot(no, Sub(r, O)); };   // >= 0: beyond the occluder, seen from the light
        // Glacier (TheSplitScreenGuy 2026-11-26: "the character shadows aren't connected correctly to the characters sometimes"):
        // the floor is many moving ice tiles 0..50 units apart in height; with the low sun each one caught its
        // piece of the shadow shifted sideways, so the shadow broke into strips that didn't touch the feet. Floor-like
        // receivers near the feet's height take the shadow of a flat floor at gy instead, draped straight down /
        // up onto the tile (forward: plane() of (x, gy, z); back: the flat floor point, then the tile's height there).
        const float flatY = gy[f];
        const bool drape = (s.stage & 0xFF) == 0x07;
        // v2 (TheSplitScreenGuy: "the shadows still did not originate from her feet, they were offset"): draped straight down /
        // up, a tile lower than the feet showed its piece of shadow lower on screen - a strip ~20 px under the front
        // foot. Now along the camera's line of sight both ways: a tile point maps to where the camera sees it on the
        // flat floor, and the flat floor's shadow point back to the tile along the same line - so on screen the
        // shadow is exactly the flat floor's (starting at the feet); only its depth follows the tile.
        auto FlatFromCam = [&](V3 r) {
            const float dy = r.y - cam.y;
            if (fabsf(dy) < 1e-3f) return V3{r.x, flatY, r.z};
            const float u = (flatY - cam.y) / dy;
            return V3{cam.x + u * (r.x - cam.x), flatY, cam.z + u * (r.z - cam.z)};
        };
        // seamed walls (g_wall): where the camera ray through a seam row meets this fighter's floor = the stand-in depth
        // of that part of the wall; it takes the shadow as if it stood there (ToWall: along the camera ray, same screen spot)
        auto standIn = [&](const customstage::ShadowWall& W, float ys) {
            if (ys < cam.y - 1.f) {
                const float z = cam.z + (flatY - cam.y) / (ys - cam.y) * (W.z - cam.z);
                if (z < W.z) return z;
            }
            return W.z;
        };
        auto wallIdx = [&](V3 a, V3 b, V3 c) -> int {
            const float mx = (a.x + b.x + c.x) / 3.f;
            for (int i = 0; i < g_nWall; i++) {
                const float z = g_wall[i].z;
                if (fabsf(a.z - z) < 1.5f && fabsf(b.z - z) < 1.5f && fabsf(c.z - z) < 1.5f && mx >= g_wSpan[i][0] && mx <= g_wSpan[i][1])
                    return i;
            }
            return -1;
        };
        auto ToWall = [&](V3 r, float zs) {
            const float u = (cam.z - zs) / (cam.z - r.z);
            return V3{cam.x + u * (r.x - cam.x), cam.y + u * (r.y - cam.y), zs};
        };
        // this fighter's rectangles per seamed wall (world; wz its stand-in depth), only those its shadow can reach
        struct WRect { float xa, xb, ya, yb, wz; };
        static WRect wrect[4096];
        int wrAt[9] = {}, nwr = 0;
        for (int i = 0; i < g_nWall; i++) {
            wrAt[i] = nwr;
            const customstage::ShadowWall& W = g_wall[i];
            const float* bb0 = fb[f];
            for (const customstage::WallRect& R : W.m->rects) {
                if (R.sr < 0 || nwr >= 4096) continue;
                float xa = W.x0 + R.c0 * W.tx, xb = W.x0 + R.c1 * W.tx, ya = W.y0 + R.r0 * W.ty, yb = W.y0 + std::min<int>(R.r1, 20000) * W.ty;
                if (xa > xb) std::swap(xa, xb);
                if (ya > yb) std::swap(ya, yb);
                const float wz = standIn(W, W.y0 + R.sr * W.ty);
                float mnx = 1e30f, mny = 1e30f, mxx = -1e30f, mxy = -1e30f;
                const V3 cn[4] = {{xa, ya, W.z}, {xb, ya, W.z}, {xa, std::min(yb, cam.y + 4000.f), W.z}, {xb, std::min(yb, cam.y + 4000.f), W.z}};
                for (const V3& q : cn) {
                    float px, py; plane(ToWall(q, wz), &px, &py);
                    mnx = std::min(mnx, px); mxx = std::max(mxx, px); mny = std::min(mny, py); mxy = std::max(mxy, py);
                }
                if (mxx < bb0[0] || mnx > bb0[2] || mxy < bb0[1] || mny > bb0[3]) continue;
                wrect[nwr++] = {xa, xb, ya, yb, wz};
            }
        }
        wrAt[g_nWall] = nwr;
        // v3 (TheSplitScreenGuy: "why is Ruby's shadow split into 2 pieces"): the snow mound behind the fighters is higher than
        // the floor, so the shadow's top (head / hat) landed on it as a separate blob above the strip at the feet,
        // and the mound's steep front took nothing (a gap between). Every receiver from 90 below to 450 above the
        // feet, steep or not, now takes the flat floor's shadow along the camera ray: on screen it is one shape
        // from the feet, lying on whatever surface is there.
        auto flatOk = [&](const V3& n, float nlen, V3 a, V3 b, V3 c) {
            (void)n; (void)nlen;
            auto in = [&](float y) { return y > flatY - 90.f && y < flatY + 450.f; };
            return drape && in(a.y) && in(b.y) && in(c.y);
        };
        // candidate triangles
        int nc = 0;
        for (int r = 0; r < pl.nRecv && nc < kMaxCand; r++) {
            const uint8_t* e = buf + pl.off[pl.recv[r]];
            auto* hh = reinterpret_cast<const uint32_t*>(e);
            uint32_t kind = hh[0];
            if ((reinterpret_cast<const uint32_t*>(e + 0x18)[9] >> 24) & 0x02) continue;   // (an occluder without shadows on it)
            const uint32_t nvv = g_rN[size_t(r)];
            const V3* w = &g_rw[g_rOff[size_t(r)]];
            const bool csF = (reinterpret_cast<const uint32_t*>(e + 0x18)[9] >> 24) & 0x04;   // a "floor" layer
            {   // (perf: the box test first - below the floor band; on the glacier also 2500+ from the feet, further
                // than any shadow reaches there)
                const float* bx = &g_rBox[size_t(r) * 6];
                if (bx[4] < ylim) continue;
                if (drape && (bx[3] < O.x - 2500.f || bx[0] > O.x + 2500.f || bx[5] < O.z - 2500.f || bx[2] > O.z + 2500.f)) continue;
                // (cull, 2026-12-19: a receiver whose pieces all take the shadow where they are - not a "floor" layer, not
                // the glacier's drape, not by a seamed wall - maps through plane() as an affine map, so its box's 8
                // corners bound every piece's plane box: missing this fighter's tile box, none of them can pass the
                // box test below)
                bool nearWall = false;
                for (int i = 0; i < g_nWall && !nearWall; i++)
                    nearWall = bx[2] <= g_wall[i].z + 1.5f && bx[5] >= g_wall[i].z - 1.5f && bx[3] >= g_wSpan[i][0] && bx[0] <= g_wSpan[i][1];
                if (g_cull && !csF && !drape && !nearWall) {
                    const float* bb = fb[f];
                    float mnx = 1e30f, mny = 1e30f, mxx = -1e30f, mxy = -1e30f;
                    for (int c = 0; c < 8; c++) {
                        float px, py;
                        plane(V3{bx[(c & 1) ? 3 : 0], bx[(c & 2) ? 4 : 1], bx[(c & 4) ? 5 : 2]}, &px, &py);
                        mnx = std::min(mnx, px); mxx = std::max(mxx, px); mny = std::min(mny, py); mxy = std::max(mxy, py);
                    }
                    if (mxx < bb[0] || mnx > bb[2] || mxy < bb[1] || mny > bb[3]) { g_pfCullRecv++; continue; }
                }
            }
            uint32_t ntri = (kind & 1) == 0 ? nvv - 2 : nvv / 3;
            // (chunk cull: as the receiver test above, per run of kChunk triangles; a "floor" layer's run only when it
            // lies wholly under eye level - the part its pieces keep - where the camera-ray map keeps it convex)
            const bool chunkAff = g_cull && !csF && !drape;
            const float csTop = std::max(flatY + 1.f, cam.y - 2.f);
            const bool chunkFl = g_cull && csF && csTop < cam.y - 1e-3f;
            const uint32_t cBase = g_cOff[size_t(r)];
            for (uint32_t k = 0; k < ntri && nc < kMaxCand; k++) {
                if (k % kChunk == 0 && (chunkAff || chunkFl)) {
                    const float* cb = &g_cBox[size_t(cBase + k / kChunk) * 6];
                    bool test = true;
                    if (chunkAff)
                        for (int i = 0; i < g_nWall && test; i++)
                            test = !(cb[2] <= g_wall[i].z + 1.5f && cb[5] >= g_wall[i].z - 1.5f && cb[3] >= g_wSpan[i][0] && cb[0] <= g_wSpan[i][1]);
                    else test = cb[4] <= csTop;
                    if (test) {
                        const float* bb = fb[f];
                        float mnx = 1e30f, mny = 1e30f, mxx = -1e30f, mxy = -1e30f;
                        for (int c = 0; c < 8; c++) {
                            const V3 q = {cb[(c & 1) ? 3 : 0], cb[(c & 2) ? 4 : 1], cb[(c & 4) ? 5 : 2]};
                            float px, py;
                            plane(chunkFl ? FlatFromCam(q) : q, &px, &py);
                            mnx = std::min(mnx, px); mxx = std::max(mxx, px); mny = std::min(mny, py); mxy = std::max(mxy, py);
                        }
                        if (mxx < bb[0] || mnx > bb[2] || mxy < bb[1] || mny > bb[3]) {
                            const uint32_t skip = std::min(ntri, k + kChunk) - k;
                            g_pfCullTri += skip;
                            k += skip - 1;
                            continue;
                        }
                    }
                }
                g_pfTriTest++;
                V3 a, b, c;
                if ((kind & 1) == 0) { a = w[k]; b = w[k + 1]; c = w[k + 2]; }
                else { a = w[3 * k]; b = w[3 * k + 1]; c = w[3 * k + 2]; }
                if (side(a) < 0 && side(b) < 0 && side(c) < 0) continue;
                if (a.y < ylim && b.y < ylim && c.y < ylim) continue;
                V3 n = Cross(Sub(b, a), Sub(c, a));
                float nlen = sqrtf(Dot(n, n));
                if (!(nlen > 1e-6f)) continue;
                // custom stage layer with shadows "floor" (customstage kShadowFloor): the picture's ground continues the
                // floor, so it shows the flat floor's shadow along the camera ray (the glacier's drape) - up to eye level
                const bool csFloor = (reinterpret_cast<const uint32_t*>(e + 0x18)[9] >> 24) & 0x04;
                const bool flBase = csFloor || flatOk(n, nlen, a, b, c);
                const int wi = flBase ? -1 : wallIdx(a, b, c);
                const float nl = Dot(n, L);
                V3 p0[3] = {a, b, c}, p1[16], p2[16];
                int m0 = Clip3(p0, 3, p1, side);
                if (m0 < 3) continue;
                m0 = Clip3(p1, m0, p2, [ylim](V3 v) { return v.y - ylim; });
                if (m0 < 3) continue;
                // (cull, 2026-12-19: a "floor" layer piece has no box test below - its points map along the camera rays.
                // Its part under eye level (the clip it gets below anyway) lies under the camera, where that map keeps a
                // convex piece convex with its corners' images as corners: so its plane box bounds everything kept of it.
                // Hotfoot's glass floor sent every one of its pieces through the clips for every fighter.)
                if (g_cull && csFloor) {
                    const float top = std::max(flatY + 1.f, cam.y - 2.f);
                    if (top < cam.y - 1e-3f) {
                        V3 tq[16];
                        const int mt = Clip3(p2, m0, tq, [top](V3 v) { return top - v.y; });
                        if (mt < 3) continue;   // (the eye-level clip below drops it too)
                        const float* bb = fb[f];
                        float mnx = 1e30f, mny = 1e30f, mxx = -1e30f, mxy = -1e30f;
                        for (int v = 0; v < mt; v++) {
                            float px, py; plane(FlatFromCam(tq[v]), &px, &py);
                            mnx = std::min(mnx, px); mxx = std::max(mxx, px); mny = std::min(mny, py); mxy = std::max(mxy, py);
                        }
                        if (mxx < bb[0] || mnx > bb[2] || mxy < bb[1] || mny > bb[3]) { g_pfCullTri++; continue; }
                    }
                }
                // the pieces of this triangle and how each takes the shadow: a seamed wall (wi) gives one per solid
                // rectangle of its picture (standing at its column's seam: see-through parts take none), and with a fixed
                // row also the painted floor under the seam (the flat floor's shadow)
                struct Job { int m; V3 v[16]; bool fl; float wz; };
                static Job jobs[192];
                int nj = 0;
                if (wi < 0) {
                    jobs[0].m = m0; for (int v = 0; v < m0; v++) jobs[0].v[v] = p2[v];
                    jobs[0].fl = flBase; jobs[0].wz = NAN; nj = 1;
                } else {
                    float tx0 = 1e30f, tx1 = -1e30f, ty0 = 1e30f, ty1 = -1e30f;
                    for (int v = 0; v < m0; v++) {
                        tx0 = std::min(tx0, p2[v].x); tx1 = std::max(tx1, p2[v].x); ty0 = std::min(ty0, p2[v].y); ty1 = std::max(ty1, p2[v].y);
                    }
                    for (int q = wrAt[wi]; q < wrAt[wi + 1] && nj < 192; q++) {
                        const WRect R = wrect[q];
                        if (R.xb < tx0 || R.xa > tx1 || R.yb < ty0 || R.ya > ty1) continue;
                        V3 qa[16], qb[16];
                        int mm = Clip3(p2, m0, qa, [&R](V3 v) { return v.x - R.xa; }); if (mm < 3) continue;
                        mm = Clip3(qa, mm, qb, [&R](V3 v) { return R.xb - v.x; }); if (mm < 3) continue;
                        mm = Clip3(qb, mm, qa, [&R](V3 v) { return v.y - R.ya; }); if (mm < 3) continue;
                        mm = Clip3(qa, mm, jobs[nj].v, [&R](V3 v) { return R.yb - v.y; }); if (mm < 3) continue;
                        jobs[nj].m = mm; jobs[nj].fl = false; jobs[nj].wz = R.wz; nj++;
                    }
                    const customstage::ShadowWall& W = g_wall[wi];
                    if (W.below && nj < 192 && !W.m->seams.empty()) {
                        const float sy = W.y0 + W.m->seams[0].sr * W.ty;
                        const int mm = Clip3(p2, m0, jobs[nj].v, [sy](V3 v) { return sy - v.y; });
                        if (mm >= 3) { jobs[nj].m = mm; jobs[nj].fl = true; jobs[nj].wz = NAN; nj++; }
                    }
                }
                for (int j = 0; j < nj && nc < kMaxCand; j++) {
                const bool fl = jobs[j].fl, flatCut = csFloor || (wi >= 0 && fl);
                const float wz = jobs[j].wz;
                const bool wr = !std::isnan(wz);
                auto fp = [&](V3 r) { return fl ? FlatFromCam(r) : wr ? ToWall(r, wz) : r; };
                int m = jobs[j].m;
                for (int v = 0; v < m; v++) p2[v] = jobs[j].v[v];
                if (!csFloor) {   // (floor layers: after the eye-level clip)
                    const float* bb = fb[f];
                    float mnx = 1e30f, mny = 1e30f, mxx = -1e30f, mxy = -1e30f;
                    for (int v = 0; v < m; v++) {
                        float px, py; plane(fp(p2[v]), &px, &py);
                        mnx = std::min(mnx, px); mxx = std::max(mxx, px); mny = std::min(mny, py); mxy = std::max(mxy, py);
                    }
                    if (mxx < bb[0] || mnx > bb[2] || mxy < bb[1] || mny > bb[3]) continue;
                }
                if (!fl && fabsf(nl) < 0.05f * nlen * sqrtf(Dot(L, L))) continue;   // grazing
                if (csFloor) {   // (above the camera the ray never meets the floor)
                    const float top = std::max(flatY + 1.f, cam.y - 2.f);
                    m = Clip3(p2, m, p1, [top](V3 v) { return top - v.y; });
                    if (m < 3) continue;
                    for (int v = 0; v < m; v++) p2[v] = p1[v];
                }
                // cut away the parts hidden behind over-the-floor layers (Occ above): per occluder, a piece is kept
                // in front of it (z >= its z), or behind it where the camera ray passes left of / right of / over its box
                struct Poly { int m; V3 v[16]; };
                constexpr int kPoly = 96;
                static Poly cur[kPoly], nxt[kPoly];
                int ncur = 1;
                cur[0].m = m;
                for (int v = 0; v < m; v++) cur[0].v[v] = p2[v];
                for (uint32_t o = effOff[size_t(r)]; o < effOff[size_t(r) + 1] && ncur; o++) {
                    const Occ oc = effOcc[o].o;
                    const float dz = cam.z - oc.z;
                    int nn = 0;
                    auto keep = [&](const V3* in, int k, auto fn) {
                        if (nn >= kPoly) return;
                        const int mm = Clip3(in, k, nxt[nn].v, fn);
                        if (mm >= 3) nxt[nn++].m = mm;
                    };
                    if (flatCut && oc.wall >= 0) {
                        // a seamed wall over a floor: what is on top on screen - the floor below each seam step, the wall
                        // above it (TheSplitScreenGuy 2026-12-13). Tests along the camera ray at the wall's own plane, left to right.
                        auto hx = [&](V3 v) { return cam.x + (v.x - cam.x) * dz / (cam.z - v.z); };
                        for (int q = 0; q < ncur; q++) {
                            V3 rest[16], t1[16], t2[16];
                            int mr = cur[q].m;
                            float lo = 1e30f, hi = -1e30f;
                            for (int v = 0; v < mr; v++) { rest[v] = cur[q].v[v]; const float h = hx(rest[v]); lo = std::min(lo, h); hi = std::max(hi, h); }
                            for (int k = g_wStepAt[oc.wall]; k < g_wStepAt[oc.wall + 1] && mr >= 3; k++) {
                                const WStep S = g_wStep[k];
                                if (S.xb < lo) continue;
                                if (S.xa > hi) break;
                                auto fa = [&](V3 v) { return (S.xa - cam.x) * (cam.z - v.z) - (v.x - cam.x) * dz; };   // left of it
                                auto fb2 = [&](V3 v) { return (v.x - cam.x) * dz - (S.xb - cam.x) * (cam.z - v.z); };  // right of it
                                auto fbl = [&](V3 v) { return (S.ys - cam.y) * (cam.z - v.z) - (v.y - cam.y) * dz; };  // under the seam
                                keep(rest, mr, fa);
                                int mi = Clip3(rest, mr, t1, [&](V3 v) { return -fa(v); });
                                if (mi >= 3) {
                                    mi = Clip3(t1, mi, t2, [&](V3 v) { return -fb2(v); });
                                    if (mi >= 3) keep(t2, mi, fbl);
                                }
                                mr = Clip3(rest, mr, t1, fb2);
                                for (int v = 0; v < mr; v++) rest[v] = t1[v];
                            }
                            if (mr >= 3 && nn < kPoly) { nxt[nn].m = mr; for (int v = 0; v < mr; v++) nxt[nn].v[v] = rest[v]; nn++; }
                        }
                    } else {
                        const float zk = effOcc[o].zk;
                        // (a "floor" picture's point stands for the flat floor point on the same camera ray: that is what
                        //  a wall standing on the floor hides - TheSplitScreenGuy 2026-12-12, The Deep: the floor picture in front of the
                        //  wall showed the long floor shadow over the wall's foot. The ray tests below are the same for both.)
                        auto fz = [&](V3 v) { return (flatCut ? FlatFromCam(v) : v).z - zk; };
                        auto fl0 = [&](V3 v) { return (oc.x0 - cam.x) * (cam.z - v.z) - (v.x - cam.x) * dz; };
                        auto fr0 = [&](V3 v) { return (v.x - cam.x) * dz - (oc.x1 - cam.x) * (cam.z - v.z); };
                        auto ft0 = [&](V3 v) { return (v.y - cam.y) * dz - (oc.y1 - cam.y) * (cam.z - v.z); };
                        for (int q = 0; q < ncur; q++) {
                            const Poly& P = cur[q];
                            V3 beh[16], r1[16], r2[16];
                            keep(P.v, P.m, fz);
                            const int mb = Clip3(P.v, P.m, beh, [&](V3 v) { return -fz(v); });
                            if (mb < 3) continue;
                            keep(beh, mb, fl0);
                            const int m1 = Clip3(beh, mb, r1, [&](V3 v) { return -fl0(v); });
                            if (m1 < 3) continue;
                            keep(r1, m1, fr0);
                            const int m2 = Clip3(r1, m1, r2, [&](V3 v) { return -fr0(v); });
                            if (m2 < 3) continue;
                            keep(r2, m2, ft0);
                        }
                    }
                    for (int q = 0; q < nn; q++) cur[q] = nxt[q];
                    ncur = nn;
                }
                for (int q = 0; q < ncur && nc < kMaxCand; q++) {
                    Cand& cd = g_cand[nc];
                    cd.n = n; cd.nd = Dot(n, a); cd.nl = nl;
                    cd.flat = fl; cd.wz = wz;
                    cd.nv = cur[q].m > 10 ? 10 : cur[q].m;
                    cd.mnx = cd.mny = 1e30f; cd.mxx = cd.mxy = -1e30f;
                    for (int v = 0; v < cd.nv; v++) {
                        cd.r[v] = cur[q].v[v];
                        plane(fp(cd.r[v]), &cd.sx[v], &cd.sy[v]);
                        cd.mnx = std::min(cd.mnx, cd.sx[v]); cd.mxx = std::max(cd.mxx, cd.sx[v]);
                        cd.mny = std::min(cd.mny, cd.sy[v]); cd.mxy = std::max(cd.mxy, cd.sy[v]);
                    }
                    nc++;
                }
                }   // (pieces)
            }
        }
        // A budget with more than two fighters on screen (2026-11-26, TheSplitScreenGuy: "the game seems to freeze whenever the
        // arches pass over the stage" - in Hero Clash on the glacier six fighters' shadows, draped over everything up
        // to 450 high, reached 1..3.5 MB a frame and the game's renderer stalled for seconds): the kShareCap
        // receiver pieces nearest the feet; a long shadow's far tip goes first. 1 vs 1 is unchanged.
        // (160 still left 1..2 MB with six fighters and the stalls; shadows off: none at all - 40)
        constexpr int kShareCap = 40;
        // (glacier only - TheSplitScreenGuy: "make sure the adjustments you're making are only for glacier map, cause hero clash
        // doesn't freeze for me on other stages"; the glacier's drape over everything up to 450 high is what grows them)
        if ((s.stage & 0xFF) == 0x07 && s.n > 2 && nc > kShareCap) {
            auto dist = [&](const Cand& cd) {
                float cx = 0.f, cz = 0.f;
                for (int v = 0; v < cd.nv; v++) { cx += cd.r[v].x; cz += cd.r[v].z; }
                cx = cx / cd.nv - O.x; cz = cz / cd.nv - O.z;
                return cx * cx + cz * cz;
            };
            std::nth_element(g_cand, g_cand + kShareCap, g_cand + nc,
                             [&](const Cand& a, const Cand& b) { return dist(a) < dist(b); });
            nc = kShareCap;
        }
        if (g_buildLive) { g_pfCasts++; g_pfCand += nc; }
        if (primary) {
            g_dbgCand[f] = nc;
            memcpy(g_dbgBox[f], fb[f], sizeof(g_dbgBox[f]));
        }
        if (!nc) return;
        // per tile of this fighter: one prim entry with every piece
        for (int t = 0; t < nt; t++) {
            const TileGeo& g = g_tg[t];
            if (g.who != f) continue;
            size_t hdr = g_blk.size();
            const uint32_t texw = g_debug == 4 ? 0xC67u : g_debug == 5 ? 0xFFFFu : g.tex;
            const bool sprite = g_debug == 7;   // prim 0x5001: sprite shader (variant 0), 7-float vertices, strips
            // 0x2003 = triangle list drawn with shader variant 1, which samples palette textures (sprite tiles);
            // 0x2001 (variant 3, the lit stage shader) draws them fully transparent (debug look 6 to compare).
            uint32_t h0[6] = {g_debug == 6 ? 0x2001u : 0x2003u, 0, 0, texw, 0, 0};
            if (!sprite) put(h0, sizeof(h0));
            uint32_t nv = 0;
            for (int ci = 0; ci < nc && nv < 3000; ci++) {
                const Cand& cd = g_cand[ci];
                if (cd.mxx < g.mnx || cd.mnx > g.mxx || cd.mxy < g.mny || cd.mny > g.mxy) continue;
                float pa[32], pb[32], qa[32], qb[32];
                for (int v = 0; v < cd.nv; v++) {
                    float dx = cd.sx[v] - g.ox, dy = cd.sy[v] - g.oy;
                    pa[v] = (dx * g.e2y - dy * g.e2x) * g.idet;
                    pb[v] = (g.e1x * dy - g.e1y * dx) * g.idet;
                }
                int m = Clip2(pa, pb, cd.nv, qa, qb, 0, 0.f, true);
                if (m >= 3) m = Clip2(qa, qb, m, pa, pb, 0, 1.f, false);
                if (m >= 3) m = Clip2(pa, pb, m, qa, qb, 1, 0.f, true);
                if (m >= 3) m = Clip2(qa, qb, m, pa, pb, 1, 1.f, false);
                if (m < 3) continue;
                float vv[32][10];
                for (int v = 0; v < m; v++) {
                    float sx = g.ox + pa[v] * g.e1x + pb[v] * g.e2x;
                    float sy = g.oy + pa[v] * g.e1y + pb[v] * g.e2y;
                    V3 S = {O.x + (sx - O.x) * tg.x, sy, O.z + (sx - O.x) * tg.z};   // back onto the occluder plane
                    V3 R;
                    if (cd.flat) {   // the flat floor's point, then along the camera ray onto the tile's plane
                        float t = (flatY - S.y) / L.y;
                        R = {S.x + t * L.x, flatY, S.z + t * L.z};
                        const V3 dv = Sub(R, cam);
                        const float den = Dot(cd.n, dv);
                        if (fabsf(den) > 1e-6f) {
                            const float u = (cd.nd - Dot(cd.n, cam)) / den;
                            if (u > 0.f) R = {cam.x + u * dv.x, cam.y + u * dv.y, cam.z + u * dv.z};
                        }
                    } else if (!std::isnan(cd.wz) && fabsf(L.z) > 1e-6f) {   // a seamed wall: its stand-in plane, then along the camera ray onto it
                        float t = (cd.wz - S.z) / L.z;
                        R = {S.x + t * L.x, S.y + t * L.y, cd.wz};
                        const V3 dv = Sub(R, cam);
                        const float den = Dot(cd.n, dv);
                        if (fabsf(den) > 1e-6f) {
                            const float u = (cd.nd - Dot(cd.n, cam)) / den;
                            if (u > 0.f) R = {cam.x + u * dv.x, cam.y + u * dv.y, cam.z + u * dv.z};
                        }
                    } else {
                        float t = (cd.nd - Dot(cd.n, S)) / cd.nl;
                        R = {S.x + t * L.x, S.y + t * L.y, S.z + t * L.z};
                    }
                    V3 dc = Sub(cam, R);
                    float dl = sqrtf(Dot(dc, dc));
                    if (dl > 1e-3f) { R.x += dc.x / dl * kBias; R.y += dc.y / dl * kBias; R.z += dc.z / dl * kBias; }
                    float* o = vv[v];
                    o[0] = R.x; o[1] = R.y; o[2] = R.z; o[3] = 0.f; o[4] = 1.f; o[5] = 0.f;
                    o[6] = g.u0 + pa[v] * g.du1 + pb[v] * g.du2;
                    o[7] = g.v0 + pa[v] * g.dv1 + pb[v] * g.dv2;
                    reinterpret_cast<uint32_t*>(o)[8] = col;
                    reinterpret_cast<uint32_t*>(o)[9] = 0;
                }
                for (int v = 1; v + 1 < m; v++) {
                    if (sprite) {
                        uint32_t hs[6] = {0x5001, 3 * 0x1C, 3, texw, 0, 0};
                        put(hs, sizeof(hs));
                        const int idx[3] = {0, v, v + 1};
                        for (int k = 0; k < 3; k++) {
                            const float* o = vv[idx[k]];
                            float sv[7] = {o[0], o[1], o[2], o[6], o[7], o[8], 0.f};
                            put(sv, sizeof(sv));
                        }
                        entries++;
                    } else {
                        // The 3D path culls back faces: keep every triangle clockwise on screen (mirrored
                        // sprites, i.e. fighters facing right, give the opposite winding).
                        float x0, y0, x1, y1, x2, y2;
                        bool swap = false;
                        if (Project(pl.proj, vv[0][0], vv[0][1], vv[0][2], &x0, &y0) &&
                            Project(pl.proj, vv[v][0], vv[v][1], vv[v][2], &x1, &y1) &&
                            Project(pl.proj, vv[v + 1][0], vv[v + 1][1], vv[v + 1][2], &x2, &y2))
                            swap = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0) > 0.f;
                        put(vv[0], 40);
                        if (swap) { put(vv[v + 1], 40); put(vv[v], 40); }
                        else { put(vv[v], 40); put(vv[v + 1], 40); }
                        nv += 3;
                    }
                    tris++;
                }
            }
            if (sprite) continue;
            if (!nv) { g_blk.resize(hdr); continue; }
            auto* hp = reinterpret_cast<uint32_t*>(g_blk.data() + hdr);
            hp[1] = nv * 40;
            hp[2] = nv;
            entries++;
        }
    };
    for (int f = 0; f < s.n; f++) {
        if (!fok[f]) continue;
        cast(f, L, no, 1.f);
    }
    // Secondary shadows from the special-move lights (TheSplitScreenGuy 2026-11-26: "add secondary shadows for the character
    // sprites when they're lit up by the effect"): atmos's effect lights placed in the stage (the previous frame's),
    // the strongest 2; each fighter within a light's reach gets a lighter shadow cast away from it - direction =
    // light -> fighter (chest height), with at least some fall (a light level with the fighter would throw an endless
    // shadow along the floor: the downward part is kept >= 0.45 x the sideways part), darkness 0.55 x light strength
    // x closeness. Not over hyper backgrounds (the stage is gone then).
    g_dbgSecondary = 0;
    if (g_secondary && g_buildLive && atmos::MoveLight() > 0 && !s.hyperBg) {
        atmos::MoveLightWorld ml[4];
        int nml = atmos::MoveLightsWorld(ml, 4);
        std::sort(ml, ml + nml, [](const atmos::MoveLightWorld& a, const atmos::MoveLightWorld& b) { return a.k > b.k; });
        if (nml > 2) nml = 2;
        int casts = 0;
        for (int j = 0; j < nml; j++) {
            const atmos::MoveLightWorld& lt = ml[j];
            for (int f = 0; f < s.n && f < 6; f++) {
                if (!fok[f]) continue;
                const Fighter& fi = s.f[f];
                V3 D = {fi.x - lt.x, fi.floor + 70.f - lt.y, 0.f - lt.z};
                float hd = sqrtf(D.x * D.x + D.z * D.z);
                float dist = sqrtf(hd * hd + D.y * D.y);
                const float reach = lt.rad * 1.3f;
                if (dist > reach || hd < 20.f) continue;   // too far, or the light is right above / inside it
                float close = 1.f - dist / reach;
                float amul = 0.55f * fminf(1.f, lt.k) * (0.35f + 0.65f * close) * (float(g_secondary) / 100.f);
                if (amul < 0.06f) continue;
                if (D.y > -0.45f * hd) D.y = -0.45f * hd;   // some fall, so the shadow ends
                V3 nof = {D.x / hd, 0.f, D.z / hd};
                if (fabsf(nof.z) < 1e-3f) nof.z = -1e-3f;   // (keep the occluder plane well defined)
                // the frame's size budget (SetBlockBudget): a secondary shadow that would push the frame past it is
                // taken back, and no more are cast this frame
                const size_t mark = g_blk.size();
                const int markE = entries;
                cast(f, D, nof, fminf(0.95f, amul));
                if (g_blk.size() > g_blkBudget) { g_blk.resize(mark); entries = markE; InterlockedIncrement(&g_secCut); j = nml; break; }
                casts++;
            }
        }
        g_dbgSecondary = casts;
    }
    // Glacier: the arch's shadow on the floor as stage triangles, here in the depth-tested 3D block (TheSplitScreenGuy 2026-11-26:
    // "I can see the left Arch's shadow coming even though the ice pillar object is in front of it, it should be
    // rendered behind" - atmos drew it as flat quads over the whole picture, props in front included). Every
    // floor-like receiver triangle near floor height is cut into pieces ~60 units across, each piece black with the
    // shade atmos's arch grid gives there (atmos::ArchFloorShade, last frame's); only shaded pieces are drawn.
    if ((s.stage & 0xFF) == 0x07 && !s.hyperBg) {
        int pieces = 0;
        for (int r = 0; r < pl.nRecv && pieces < 3000; r++) {
            const uint8_t* e = buf + pl.off[pl.recv[r]];
            auto* hh = reinterpret_cast<const uint32_t*>(e);
            const uint32_t kind = hh[0], cnt = hh[2] < 1024 ? hh[2] : 1024;
            if (cnt < 3) continue;
            const uint32_t ntri = (kind & 1) == 0 ? cnt - 2 : cnt / 3;
            size_t hdr = g_blk.size();
            uint32_t nv = 0;
            // v2 (TheSplitScreenGuy: "the game seems to freeze whenever the arches pass over the stage"; Hero Clash recordings froze
            // 1..2 s at a time, not with stageFx off): v1's pieces were 0x2003 (the sprite path, palette textures) with
            // no texture (0xFFFF) - now 0x2001 (the stage's own lit path) with the receiver's own texture and uvs,
            // coloured black: rgb = tex x 0 = black, alpha = the texture's (opaque floor) x the shade
            auto open = [&]() {
                hdr = g_blk.size();
                uint32_t h0[6] = {0x2001, 0, 0, hh[3], 0, 0};
                put(h0, sizeof(h0));
                nv = 0;
            };
            auto close = [&]() {
                if (!nv) { g_blk.resize(hdr); return; }
                auto* hp = reinterpret_cast<uint32_t*>(g_blk.data() + hdr);
                hp[1] = nv * 40; hp[2] = nv;
                entries++;
            };
            open();
            for (uint32_t k = 0; k < ntri; k++) {
                V3 p[3];
                float tu[3], tv[3];
                for (int j = 0; j < 3; j++) {
                    const uint32_t v = (kind & 1) == 0 ? k + j : 3 * k + j;
                    const float* q = reinterpret_cast<const float*>(e + 0x18 + v * 40);
                    p[j] = g_rw[g_rOff[size_t(r)] + v];   // (the frame's cache, above)
                    tu[j] = q[6]; tv[j] = q[7];
                }
                bool low = true;
                for (int j = 0; j < 3; j++) low &= p[j].y > -160.f && p[j].y < 90.f;
                if (!low) continue;
                const V3 e1 = Sub(p[1], p[0]), e2 = Sub(p[2], p[0]);
                const V3 nn = Cross(e1, e2);
                const float nlen = sqrtf(Dot(nn, nn));
                if (!(nlen > 1e-6f) || fabsf(nn.y) < 0.6f * nlen) continue;   // floor-like only
                float ml = sqrtf(Dot(e1, e1));
                ml = std::max(ml, sqrtf(Dot(e2, e2)));
                { V3 e3 = Sub(p[2], p[1]); ml = std::max(ml, sqrtf(Dot(e3, e3))); }
                // (v3: pieces ~140 across, at most 8 x 8 per triangle - at ~60 / 16 x 16, Hero Clash's wide shade
                // (the cliffs) made up to 12 000 pieces, 2.6..3.3 MB a frame, and the game's renderer stalled for
                // seconds; TheSplitScreenGuy: "the game seems to freeze whenever the arches pass over the stage")
                const int N = std::min(8, std::max(1, int(ceilf(ml / 140.f))));
                // the sub-grid's points (barycentric a = i / N along e1, b = j / N along e2) and their shade
                V3 gp[9][9];
                float ga[9][9], gu[9][9], gw[9][9];
                bool any = false;
                for (int i = 0; i <= N; i++)
                    for (int j = 0; i + j <= N; j++) {
                        const float a = float(i) / N, b = float(j) / N;
                        V3 g = {p[0].x + a * e1.x + b * e2.x, p[0].y + a * e1.y + b * e2.y, p[0].z + a * e1.z + b * e2.z};
                        ga[i][j] = atmos::ArchFloorShade(g.x, g.z);
                        gu[i][j] = tu[0] + a * (tu[1] - tu[0]) + b * (tu[2] - tu[0]);
                        gw[i][j] = tv[0] + a * (tv[1] - tv[0]) + b * (tv[2] - tv[0]);
                        any |= ga[i][j] > 0.004f;
                        V3 dc = Sub(cam, g);
                        const float dl = sqrtf(Dot(dc, dc));
                        if (dl > 1e-3f) { g.x += dc.x / dl * kBias; g.y += dc.y / dl * kBias; g.z += dc.z / dl * kBias; }
                        gp[i][j] = g;
                    }
                if (!any) continue;
                auto piece = [&](int i0, int j0, int i1, int j1, int i2, int j2) {
                    if (ga[i0][j0] <= 0.004f && ga[i1][j1] <= 0.004f && ga[i2][j2] <= 0.004f) return;
                    if (nv + 3 > 2997) { close(); open(); }
                    const int I[3] = {i0, i1, i2}, J[3] = {j0, j1, j2};
                    float vv[3][10];
                    for (int c = 0; c < 3; c++) {
                        const V3& g = gp[I[c]][J[c]];
                        float* o = vv[c];
                        o[0] = g.x; o[1] = g.y; o[2] = g.z; o[3] = 0.f; o[4] = 1.f; o[5] = 0.f;
                        o[6] = gu[I[c]][J[c]]; o[7] = gw[I[c]][J[c]];
                        const float al = ga[I[c]][J[c]] > 1.f ? 1.f : ga[I[c]][J[c]];
                        reinterpret_cast<uint32_t*>(o)[8] = uint32_t(al * 255.f + 0.5f) << 24;
                        reinterpret_cast<uint32_t*>(o)[9] = 0;
                    }
                    float x0, y0, x1, y1, x2, y2;
                    bool swap = false;
                    if (Project(pl.proj, vv[0][0], vv[0][1], vv[0][2], &x0, &y0) &&
                        Project(pl.proj, vv[1][0], vv[1][1], vv[1][2], &x1, &y1) &&
                        Project(pl.proj, vv[2][0], vv[2][1], vv[2][2], &x2, &y2)) {
                        // off screen (all three corners past the same edge): not drawn
                        if ((x0 < -1.05f && x1 < -1.05f && x2 < -1.05f) || (x0 > 1.05f && x1 > 1.05f && x2 > 1.05f) ||
                            (y0 < -1.05f && y1 < -1.05f && y2 < -1.05f) || (y0 > 1.05f && y1 > 1.05f && y2 > 1.05f))
                            return;
                        swap = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0) > 0.f;   // (clockwise on screen, as above)
                    }
                    put(vv[0], 40);
                    if (swap) { put(vv[2], 40); put(vv[1], 40); } else { put(vv[1], 40); put(vv[2], 40); }
                    nv += 3;
                    pieces++;
                };
                for (int i = 0; i < N; i++)
                    for (int j = 0; i + j < N; j++) {
                        piece(i, j, i + 1, j, i, j + 1);
                        if (i + j + 1 < N) piece(i + 1, j, i + 1, j + 1, i, j + 1);
                    }
            }
            close();
        }
        static ULONGLONG lastLog = 0;
        if (pieces && GetTickCount64() - lastLog > 2000) { lastLog = GetTickCount64(); Logf("shadow: glacier arch floor shade %d pieces", pieces); }
    }
    return entries;
}

// A stage on which nothing takes our shadows, without a light of its own: the game's round shadows stay, but they all lie on the
// ground floor. Each one goes up to the floor its hero is over (Marrowgate Museum, four storeys, 2026-12-27). False = nothing to move.
bool RaiseRound(uint8_t* out, const Snap& s, const Plan& pl) {
    bool any = false, moved = false;
    for (int f = 0; f < s.n; f++) if (s.f[f].floor > 1.f) any = true;
    if (!any) return false;
    __try {
        const float* m = nullptr;
        for (int i = 0; i < pl.count; i++) {
            auto* h = reinterpret_cast<uint32_t*>(out + pl.off[i]);
            if (h[0] == 7 && h[1] == 0x40) { m = reinterpret_cast<const float*>(out + pl.off[i] + 0x18); continue; }
            if (!pl.hide[i] || !m || !h[2] || h[1] % h[2]) continue;
            float bx, by, best = 1e9f;
            if (!Project(pl.proj, m[12], m[13], m[14], &bx, &by)) continue;
            int who = -1;
            for (int f = 0; f < s.n; f++) {
                float fx, fy;
                if (Project(pl.proj, s.f[f].x, 0.f, 0.f, &fx, &fy) && fabsf(fx - bx) < best) { best = fabsf(fx - bx); who = f; }
            }
            static int logs = 0;
            if (logs < 12) { logs++; Logf("shadow: round one at %.0f, %.0f, %.0f (ndc %.3f) -> rec%d x %.0f floor %.0f (off by %.3f)", m[12], m[13], m[14], bx, who < 0 ? -1 : s.f[who].rec, who < 0 ? 0.f : s.f[who].x, who < 0 ? 0.f : s.f[who].floor, best); }
            if (who < 0 || best > 0.05f || s.f[who].floor <= 1.f) continue;
            const uint32_t stride = h[1] / h[2];
            for (uint32_t v = 0; v < h[2]; v++) reinterpret_cast<float*>(out + pl.off[i] + 0x18 + v * stride)[1] += s.f[who].floor / m[5];
            moved = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return moved;
}

// Copies the frame with the round shadows collapsed and blk inserted before entry `at`.
bool Build3DSafe(const uint8_t* buf, const Snap& s, const Plan& pl, int& tris, int& be) {
    __try {
        be = Build3D(buf, s, pl, tris);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

size_t EmitBlock(const uint8_t* buf, int bytes, const Plan& pl, int at, const std::vector<uint8_t>& blk, uint8_t* out, size_t cap) {
    size_t w = 0;
    __try {
        for (int i = 0; i <= pl.count; i++) {
            if (i == at) {
                if (w + blk.size() > cap) return 0;
                if (!blk.empty()) memcpy(out + w, blk.data(), blk.size());
                w += blk.size();
            }
            if (i == pl.count) break;
            uint32_t end = i + 1 < pl.count ? pl.off[i + 1] : uint32_t(bytes);
            uint32_t n = end - pl.off[i];
            if (w + n > cap) return 0;
            memcpy(out + w, buf + pl.off[i], n);
            if (pl.hide[i]) {
                auto* hh = reinterpret_cast<uint32_t*>(out + w);
                if (hh[2] && hh[1] % hh[2] == 0) {
                    uint32_t stride = hh[1] / hh[2];
                    for (uint32_t v = 0; v < hh[2]; v++) {
                        auto* fv = reinterpret_cast<float*>(out + w + 0x18 + v * stride);
                        fv[0] = fv[1] = fv[2] = 0.f;
                    }
                }
            }
            w += n;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return w;
}

}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }
void SetStyle(int style) {
    if (style < 0 || style > 2) style = 2;
    int old = Style();
    if (old != style) Logf("shadow: style %d (%s)", style, style == 2 ? "projected on the stage" : style == 1 ? "flat sprite" : "vanilla");
    InterlockedExchange(&g_sprite, style ? 1 : 0);
    if (style) InterlockedExchange(&g_style, style);
}
int Style() { return g_sprite ? static_cast<int>(g_style) : 0; }
void SetFollow(int mode) {
    if (mode < 0 || mode > 2) mode = 1;
    if (mode != g_follow) Logf("shadow: follow moving stages = %d (%s)", mode, mode == 2 ? "kept behind" : mode ? "full" : "off");
    InterlockedExchange(&g_follow, mode);
}
int Follow() { return static_cast<int>(g_follow); }
void SetMoveShadows(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 200) pct = 200;
    InterlockedExchange(&g_secondary, pct);
    Logf("shadow: effect shadows %d%%", pct);
}
int MoveShadows() { return static_cast<int>(g_secondary); }
void SetBlockBudget(long long bytes) { g_blkBudget = bytes <= 0 ? 0 : size_t(bytes); }
int TakeSecondaryCuts() { return int(InterlockedExchange(&g_secCut, 0)); }
void SetCull(bool on) { g_cull = on; }
void SetCullCheck(bool on) { g_cullCheck = on; }
void SetOccMerge(bool on) { g_occMerge = on; }
void PerfDetail(char* out, int n) {
    const int f = g_pfFrames > 0 ? g_pfFrames : 1;
    snprintf(out, size_t(n), "plan %.2f, build %.2f, copy %.2f, reflection %.2f ms | per frame: %.1f casts, %.0f candidates, %.0f triangles out, "
             "%.0f receiver triangles tested, culled %.1f receivers + %.0f floor pieces%s",
             g_pfPlan / f, g_pfBuild / f, g_pfEmit / f, g_pfRefl / f, double(g_pfCasts) / f, double(g_pfCand) / f, double(g_pfTris) / f,
             double(g_pfTriTest) / f, double(g_pfCullRecv) / f, double(g_pfCullTri) / f, g_cull ? "" : " (cull off)");
    g_pfPlan = g_pfBuild = g_pfEmit = g_pfRefl = 0;
    g_pfCasts = g_pfCand = g_pfTris = g_pfTriTest = g_pfCullRecv = g_pfCullTri = 0;
    g_pfFrames = 0;
}
void SetBypass(bool on) { InterlockedExchange(&g_bypass, on ? 1 : 0); }
void CycleDebug() {
    LONG v = (g_debug + 1) % 8;
    InterlockedExchange(&g_debug, v);
    Logf("shadow: debug look %ld (0 normal, 1 plain copies shifted, 2 opaque black, 3 translucent colour)", v);
}
void RequestDump() { InterlockedExchange(&g_dumpReq, 1); InterlockedExchange(&g_geoN, 1); InterlockedExchange(&g_geoReq, 1); }
void RequestGeoBurst(int n) { n = n < 2 ? 2 : n > 1800 ? 1800 : n; InterlockedExchange(&g_geoN, n); InterlockedExchange(&g_geoReq, n); }
void RequestMotionLog(int seconds) {
    InterlockedExchange(&g_motionLen, seconds > 0 ? LONG(seconds < 900 ? seconds : 900) * 60 : kMotionFrames);
    InterlockedExchange(&g_motionReq, 1);
}

void TakeSnapshot(int slot, bool valid) {
    if (slot < 0 || slot > kLive) return;
    Snap s;
    s.valid = valid && (g_sprite || g_measureTops) && ReadFighters(s);   // (the arrows' sprite tops need it too)
    AcquireSRWLockExclusive(&g_snapLock);
    g_snap[slot] = s;
    ReleaseSRWLockExclusive(&g_snapLock);
}

// ---- Live reflections (future-work item 28, 2026-12-10) ----------------------------------------------------
// On a custom stage with "reflection" (customstage::ReflectNow): every fighter body tile is copied once more,
// right before the sprites (over the stage, under the fighters), mirrored about that fighter's floor line on
// screen (squashed by "squash"), tinted with the stage's colour; the opacity fades to 0 "fade" fighters' pixels
// below the floor line (per vertex), and "ripple" wobbles it sideways by depth (vertices at the same height move
// together, so neighbouring tiles stay joined). Mirroring flips the winding: vertices 0 <-> 1 and 2 <-> 3 swap.
Plan g_plan2;
bool AddReflection(const uint8_t* buf, int bytes, int count, const Snap& s, const customstage::Reflection& R,
                   std::vector<uint8_t>& out, int& outBytes, int& outCount) {
    Plan& pl = g_plan2;
    PlanFrame(buf, bytes, count, s, pl);
    if (!pl.haveProj || !pl.haveSproj || pl.ins < 0 || pl.first < 0 || pl.nTiles <= 0 || pl.count != count) return false;
    // sprite space y -> screen: ndc = sa * y + sb (flat projection, affine)
    // (orthographic, row vectors: ndc_y = y * P[5] + P[13], w = P[15]; its view half is unused)
    const float pw = fabsf(pl.sproj[15]) > 1e-6f ? pl.sproj[15] : 1.f;
    const float sa = pl.sproj[5] / pw, sb = pl.sproj[13] / pw;
    if (!(fabsf(sa) > 1e-6f)) return false;
    // The mirror line per fighter, in sprite space: the bottom of its lowest tile (its feet), lowered by its height
    // off the floor (the stage camera gives the scale; the two spaces don't share an origin, so only distances
    // are taken from it). y grows upwards when sa > 0.
    const float up = sa > 0.f ? 1.f : -1.f;
    float low[6];
    for (int f = 0; f < 6; f++) low[f] = 1e30f;
    __try {
        for (int t = 0; t < pl.nTiles; t++) {
            const auto* q = reinterpret_cast<const float*>(buf + pl.off[pl.tile[t]] + 0x18);
            for (int k = 0; k < 4; k++) low[pl.who[t]] = std::min(low[pl.who[t]], q[k * 7 + 1] * up);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    struct RA { float gy, fadeNdc; bool ok; } ra[6] = {};
    for (int f = 0; f < s.n; f++) {
        float gx, gy, hx, hy, fx, fy;
        if (low[f] > 1e29f) continue;
        if (!Project(pl.proj, s.f[f].x, s.f[f].floor, 0.f, &gx, &gy) || !Project(pl.proj, s.f[f].x, s.f[f].floor + 100.f, 0.f, &hx, &hy) ||
            !Project(pl.proj, s.f[f].x, s.f[f].y, 0.f, &fx, &fy)) continue;
        const float per100 = hy - gy;
        if (!(per100 > 1e-5f)) continue;
        const float lift = std::max(0.f, (fy - gy) / fabsf(sa));   // height off the floor, sprite units
        ra[f] = {(low[f] - lift) * up, fabsf(per100 * R.fade / 100.f / sa), true};
    }
    const float T = float(GetTickCount64() % 100000) / 1000.f;
    __try {
        auto entry = [&](int i) -> uint32_t { return (i + 1 < pl.count ? pl.off[i + 1] : uint32_t(bytes)) - pl.off[i]; };
        size_t need = size_t(bytes) + size_t(pl.nTiles) * (0x18 + 4 * 0x1C);
        for (int i = pl.ins; i < pl.first; i++) need += entry(i);
        if (out.size() < need) out.resize(need);
        uint8_t* o = out.data();
        size_t w = 0;
        memcpy(o, buf, pl.off[pl.first]);   // everything up to the first sprite (its state commands included)
        w = pl.off[pl.first];
        int added = 0;
        for (int t = 0; t < pl.nTiles; t++) {
            const int i = pl.tile[t];
            const RA& a = ra[pl.who[t]];
            const uint32_t n = entry(i);
            if (!a.ok || n != 0x18 + 4 * 0x1C) continue;
            const auto* src = reinterpret_cast<const float*>(buf + pl.off[i] + 0x18);
            const uint32_t c0 = reinterpret_cast<const uint32_t*>(src)[5];
            if ((c0 & 0xFFFFFF) == 0 && (c0 >> 24) < 0xFF) continue;   // a flat-style shadow copy, not the fighter
            memcpy(o + w, buf + pl.off[i], 0x18);
            auto* dst = reinterpret_cast<float*>(o + w + 0x18);
            static const int kOrder[4] = {1, 0, 3, 2};
            for (int k = 0; k < 4; k++) {
                const float* q = src + kOrder[k] * 7;
                float* d = dst + k * 7;
                memcpy(d, q, 0x1C);
                const float y = a.gy - (q[1] - a.gy) * R.squash, depth = fabsf(a.gy - y);
                const float fade = std::max(0.f, 1.f - depth / std::max(1e-4f, a.fadeNdc));
                d[1] = y;
                d[0] = q[0] + R.ripple * 0.012f * fabsf(sa) / std::max(1e-4f, fabsf(sa)) * std::min(1.f, depth / std::max(1e-4f, a.fadeNdc)) * std::sin(T * 2.3f + (y / std::max(1e-4f, a.fadeNdc)) * 40.f);
                const uint32_t al = uint32_t(std::lround(std::min(1.f, R.amount * fade) * 255.f));
                reinterpret_cast<uint32_t*>(d)[5] = al << 24 | (R.rgb & 0xFFFFFF);
            }
            w += n;
            added++;
        }
        const size_t rest = size_t(bytes) - pl.off[pl.ins];   // the sprites' state commands again, then the sprites and the rest
        memcpy(o + w, buf + pl.off[pl.ins], rest);
        w += rest;
        outBytes = int(w);
        outCount = count + added + (pl.first - pl.ins);
        return added > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool RewriteShadows(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes, int& outCount);
// Sprite tops (Team Play arrows, TheSplitScreenGuy 2026-12-10: "15 pixels above the top of the sprite"): per record, the highest
// NDC y of its body tiles (kind 0x4000, 4 vertices, its palette) in the sprite block (the Hero Clash zoom has
// already been applied: the draw filter runs before this rewrite).
volatile LONG g_topBits[6] = {};
volatile LONGLONG g_topAt[6] = {};
void MeasureTops(const uint8_t* buf, int bytes, int count, const Snap& s) {
    float top[6];
    for (float& t : top) t = -9.f;
    __try {
        int phase = 0;
        const float* sp = nullptr;
        uint32_t p = 0;
        for (int i = 0; i < count; i++) {
            if (p + 0x18 > uint32_t(bytes)) break;
            auto* h = reinterpret_cast<const uint32_t*>(buf + p);
            const uint32_t kind = h[0], size = h[1], cnt = h[2], tex = h[3];
            if (p + 0x18 + size > uint32_t(bytes)) break;
            auto* d = reinterpret_cast<const float*>(buf + p + 0x18);
            if (kind == 4 && size == 0x80) {
                if (Flat(d)) phase = phase == 0 ? 1 : (phase == 2 || phase == 4) ? 3 : phase;
                else if (phase == 1) phase = 2;
                else if (phase >= 3) phase = 4;
                if (Flat(d) && phase == 3) sp = d;
            } else if (kind == 0x4000 && phase == 3 && sp && (tex & 0xFFFF) >= 0x10 && (tex & 0xFFFF) < 0xF80 &&
                       cnt == 4 && size == 4 * 0x1C) {
                const uint8_t pal = static_cast<uint8_t>(tex >> 16);
                for (int f = 0; f < s.n; f++) {
                    if (s.f[f].pal != pal) continue;
                    // (the tile vertices are already in screen NDC - zoomed and shifted by the draw filter; the flat
                    // projection's w row is 0, so it isn't applied: a test log 2026-12-10 had feet ~ -0.5, heads ~ 0.1)
                    for (int v = 0; v < 4; v++) {
                        const float y = d[v * 7 + 1];
                        if (std::isfinite(y) && y > top[s.f[f].rec] && y < 2.f) top[s.f[f].rec] = y;
                    }
                    break;
                }
            }
            p += 0x18 + size;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    const LONGLONG now = static_cast<LONGLONG>(GetTickCount64());
    for (int r = 0; r < 6; r++) {
        if (top[r] < -2.f) continue;
        LONG bits;
        memcpy(&bits, &top[r], 4);
        InterlockedExchange(&g_topBits[r], bits);
        InterlockedExchange64(&g_topAt[r], now);
    }
}
void SetMeasureTops(bool on) { InterlockedExchange(&g_measureTops, on ? 1 : 0); }
bool SpriteTop(int rec, float* ndcY) {
    if (rec < 0 || rec >= 6) return false;
    if (static_cast<LONGLONG>(GetTickCount64()) - g_topAt[rec] > 150) return false;   // not seen lately
    LONG bits = g_topBits[rec];
    memcpy(ndcY, &bits, 4);
    return true;
}
bool Rewrite(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes, int& outCount) {
    if (g_measureTops && slot == kLive && buf && bytes > 0) {
        Snap ms;
        AcquireSRWLockShared(&g_snapLock);
        ms = g_snap[slot];
        ReleaseSRWLockShared(&g_snapLock);
        if (ms.valid) MeasureTops(buf, bytes, count, ms);
    }
    const bool ok = RewriteShadows(buf, bytes, count, slot, out, outBytes, outCount);
    // Live reflections are off (experimental; TheSplitScreenGuy 2026-12-20): stage.json "reflection" is ignored.
    constexpr bool kLiveReflections = false;
    customstage::Reflection R;
    if (!kLiveReflections || g_bypass || slot < 0 || slot > kLive || !customstage::ReflectNow(slot, &R)) return ok;
    Snap s;
    AcquireSRWLockShared(&g_snapLock);
    s = g_snap[slot];
    ReleaseSRWLockShared(&g_snapLock);
    if (!s.valid || s.hyperBg) return ok;
    static std::vector<uint8_t> tmp;
    int tb = 0, tc = 0;
    LARGE_INTEGER r0, r1;
    QueryPerformanceCounter(&r0);
    const bool rok = AddReflection(ok ? out.data() : buf, ok ? outBytes : bytes, ok ? outCount : count, s, R, tmp, tb, tc);
    QueryPerformanceCounter(&r1);
    if (slot == kLive) g_pfRefl += PfMs(r0, r1);
    static int s_rlog = 0;
    if (slot == kLive && (++s_rlog <= 3 || s_rlog % 600 == 0))
        Logf("shadow: reflection %s (tiles %d, ins %d first %d proj %d, %d fighters, +%d cmds)", rok ? "drawn" : "skipped", g_plan2.nTiles, g_plan2.ins, g_plan2.first, g_plan2.haveProj ? 1 : 0, s.n, rok ? tc - (ok ? outCount : count) : 0);
    if (!rok) return ok;
    out.swap(tmp);
    outBytes = tb;
    outCount = tc;
    return true;
}
bool RewriteShadows(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes, int& outCount) {
    if (!buf || bytes <= 0 || slot < 0 || slot > kLive) return false;
    if (g_bypass) return false;   // Insert: the vanilla look (the game's round shadows)
    if (slot == kLive && g_geoReq > 0) {
        const LONG left = InterlockedDecrement(&g_geoReq) + 1;
        DumpGeo(buf, bytes, count, g_geoN > 1 ? int(g_geoN - left) : -1);
    }
    if (slot == kLive) LogMotion(buf, bytes, count);
    if (!g_sprite) return false;
    Snap s;
    AcquireSRWLockShared(&g_snapLock);
    s = g_snap[slot];
    ReleaseSRWLockShared(&g_snapLock);
    if (!s.valid) return false;
    g_csOn = customstage::ShadowNow(slot, g_csL, &g_csDark);
    g_nWall = g_csOn ? customstage::WallsNow(slot, g_wall, 8) : 0;
    {   // the walls' x spans and seam steps in world units (sorted by x; a mirrored wall's columns run right to left)
        int n = 0;
        for (int i = 0; i < g_nWall; i++) {
            const customstage::ShadowWall& W = g_wall[i];
            const float e0 = W.x0, e1 = W.x0 + W.m->w * W.tx;
            g_wSpan[i][0] = std::min(e0, e1); g_wSpan[i][1] = std::max(e0, e1);
            g_wStepAt[i] = n;
            for (const customstage::WallSeam& q : W.m->seams) {
                if (q.sr < 0 || n >= 4096) continue;
                float xa = W.x0 + q.c0 * W.tx, xb = W.x0 + q.c1 * W.tx;
                if (xa > xb) std::swap(xa, xb);
                g_wStep[n++] = {xa, xb, W.y0 + q.sr * W.ty};
            }
            std::sort(g_wStep + g_wStepAt[i], g_wStep + n, [](const WStep& a, const WStep& b) { return a.xa < b.xa; });
        }
        g_wStepAt[g_nWall] = n;
    }
    Plan& pl = g_plan;
    // Diagnostics: a frame the shadows give up on shows the vanilla round shadows (TheSplitScreenGuy: brief flashes in the
    // airship rain phase). Log why (rate limited) and dump the first such frame.
    static int s_fails = 0, s_ok = 0;
    static bool s_dumped = false;
    auto failed = [&](const char* why) {
        if (slot != kLive) return false;
        s_fails++;
        if (s_fails <= 20 || s_fails % 200 == 0)
            Logf("shadow: frame skipped (%s) stage %02X: %d cmds, proj %d ins3d %d ins %d recv %d tiles %d (fails %d, ok %d)",
                 why, s.stage & 0xFF, count, pl.haveProj ? 1 : 0, pl.ins3d, pl.ins, pl.nRecv, pl.nTiles, s_fails, s_ok);
        if (!s_dumped && s_ok > 30 && pl.nRecv > 0) {
            s_dumped = true;
            // the frame's projection blocks: F = flat / P = 3D, with its 0x4000 prims (and how many carry a palette)
            std::string seq;
            uint32_t p = 0;
            int q = 0, qp = 0;
            char cur = 0;
            for (int i = 0; i < count && p + 0x18 <= uint32_t(bytes); i++) {
                auto* h = reinterpret_cast<const uint32_t*>(buf + p);
                if (p + 0x18 + h[1] > uint32_t(bytes)) break;
                if (h[0] == 4 && h[1] == 0x80) {
                    auto* d = reinterpret_cast<const float*>(buf + p + 0x18);
                    char c = Flat(d) ? 'F' : 'P';
                    char pv[64];
                    sprintf_s(pv, "[%.3f %.3f %.3f %.3f %.3f]", d[0], d[5], d[9], d[12], d[13]);
                    if (c != cur) seq += pv;
                    if (c != cur) {
                        if (cur) seq += std::string(1, cur) + "(" + std::to_string(q) + "/" + std::to_string(qp) + ") ";
                        cur = c; q = qp = 0;
                    }
                } else if (h[0] == 0x4000) { q++; if (h[3] >> 16) qp++; }
                p += 0x18 + h[1];
            }
            seq += std::string(1, cur ? cur : '?') + "(" + std::to_string(q) + "/" + std::to_string(qp) + ")";
            Logf("shadow: skipped frame blocks: %s", seq.c_str());
            { wchar_t fp[MAX_PATH]; swprintf_s(fp, L"%s\\cmds_shadowfail.txt", partylog::Dir().c_str()); DumpOut(buf, count, buf + bytes, fp); }
            Logf("shadow: skipped frame dumped -> logs\\cmds_shadowfail.txt");
        }
        return false;
    };
    LARGE_INTEGER q0, q1, q2, q3;
    QueryPerformanceCounter(&q0);
    const bool planned = PlanFrame(buf, bytes, count, s, pl);
    QueryPerformanceCounter(&q1);
    if (slot == kLive) { g_pfPlan += PfMs(q0, q1); g_pfFrames++; }
    if (!planned) {
        // Frames whose fighter sprites aren't drawn at all (the airship's lightning: the tiles come under the 3D
        // projection, which draws nothing - TheSplitScreenGuy saw the vanilla round shadows flash): no fighters to shape our
        // shadows from, so just hide the round ones (PlanFrame marked them) for those few frames.
        // Also a custom stage with nothing that takes shadows (a floating stage without a floor, 2026-12-26): the round ones lay
        // on the missing floor, far under the heroes.
        if (pl.haveProj && (pl.nTiles == 0 || (g_csOn && pl.nRecv == 0)) && pl.count == count) {
            int nh = 0;
            for (int i = 0; i < count; i++) nh += pl.hide[i];
            if (nh) {
                if (out.size() < size_t(bytes)) out.resize(size_t(bytes));
                memcpy(out.data(), buf, size_t(bytes));
                for (int i = 0; i < count; i++) {
                    if (!pl.hide[i]) continue;
                    auto* h = reinterpret_cast<uint32_t*>(out.data() + pl.off[i]);
                    if (!h[2] || h[1] % h[2]) continue;
                    uint32_t stride = h[1] / h[2];
                    for (uint32_t v = 0; v < h[2]; v++) {
                        auto* f = reinterpret_cast<float*>(out.data() + pl.off[i] + 0x18 + v * stride);
                        f[0] = f[1] = f[2] = 0.f;
                    }
                }
                outBytes = bytes;
                outCount = count;
                static int s_hideLogs = 0;
                if (slot == kLive && s_hideLogs < 5) { s_hideLogs++; Logf("shadow: %s this frame - %d round shadows hidden", pl.nTiles ? "nothing to cast on" : "no fighter tiles", nh); }
                return true;
            }
        }
        if (pl.haveProj && !g_csOn && pl.nRecv == 0 && pl.count == count) {
            if (out.size() < size_t(bytes)) out.resize(size_t(bytes));
            memcpy(out.data(), buf, size_t(bytes));
            if (RaiseRound(out.data(), s, pl)) { outBytes = bytes; outCount = count; return true; }
        }
        return failed("plan");
    }
    if (slot == kLive) s_ok++;
    if (g_style == 2) {
        ReadTune();
        int tris = 0, be = 0;
        g_buildLive = slot == kLive;
        // [debug] shadowCullCheck=1: every 30th live frame is built once more with the culling off and the two blocks
        // compared byte for byte (the culling must not change a single shadow triangle)
        static int s_chk = 0, s_same = 0, s_diff = 0;
        const long long casts0 = g_pfCasts, cand0 = g_pfCand, tt0 = g_pfTriTest, cr0 = g_pfCullRecv, ct0 = g_pfCullTri;
        if (g_cullCheck && g_cull && slot == kLive && ++s_chk % 30 == 0) {
            static std::vector<uint8_t> ref;
            int rt = 0, rb = 0;
            g_cull = false;
            const bool rok = Build3DSafe(buf, s, pl, rt, rb);
            g_cull = true;
            ref = g_blk;
            int ct = 0, cbe = 0;
            const bool cok = Build3DSafe(buf, s, pl, ct, cbe);
            const bool same = rok && cok && ref == g_blk && rt == ct && rb == cbe;
            (same ? s_same : s_diff)++;
            if ((!same && s_diff <= 20) || (s_same + s_diff) % 20 == 0)
                Logf("shadow: cull check %s (off: %zu bytes %d tris, on: %zu bytes %d tris) - same %d, different %d",
                     same ? "same" : "DIFFERENT", ref.size(), rt, g_blk.size(), ct, s_same, s_diff);
            g_pfCasts = casts0; g_pfCand = cand0; g_pfTriTest = tt0; g_pfCullRecv = cr0; g_pfCullTri = ct0;   // (not counted)
        }
        const bool built = Build3DSafe(buf, s, pl, tris, be);
        QueryPerformanceCounter(&q2);
        if (slot == kLive) { g_pfBuild += PfMs(q1, q2); g_pfTris += tris; }
        else { g_pfCasts = casts0; g_pfCand = cand0; g_pfTriTest = tt0; g_pfCullRecv = cr0; g_pfCullTri = ct0; }   // (live frame only)
        if (!built) return failed("build exception");
        if (slot == kLive && g_dbgSecondary) {
            static ULONGLONG lastSec = 0;
            if (GetTickCount64() - lastSec > 10000) { lastSec = GetTickCount64(); Logf("shadow: %d secondary shadows (special-move lights) this frame", g_dbgSecondary); }
            g_dbgSecondary = 0;
        }
        size_t cap = size_t(bytes) + g_blk.size() + 0x400;
        if (cap < 0x200000) cap = 0x200000;
        if (out.size() < cap) out.resize(cap);
        size_t w = EmitBlock(buf, bytes, pl, pl.ins3d, g_blk, out.data(), out.size());
        QueryPerformanceCounter(&q3);
        if (slot == kLive) g_pfEmit += PfMs(q2, q3);
        if (!w) return failed("emit");
        outBytes = static_cast<int>(w);
        outCount = count + be;
        if (InterlockedExchange(&g_dumpReq, 0)) {
            DumpOut(out.data(), outCount, out.data() + w);
            for (int f = 0; f < s.n; f++)
                Logf("shadow dump: fighter %d pal 0x%02X x %.1f y %.1f floor %.1f: plane box %.1f %.1f .. %.1f %.1f, %d candidate triangles",
                     f, s.f[f].pal, s.f[f].x, s.f[f].y, s.f[f].floor, g_dbgBox[f][0], g_dbgBox[f][1], g_dbgBox[f][2],
                     g_dbgBox[f][3], g_dbgCand[f]);
            Logf("shadow dump: sprite planes z %.1f / %.1f (fighters 0 / 1); stage %02X follow %ld scenery %s light (%.3f %.3f %.3f)%s", g_dbgZp0, g_dbgZp1, s.stage & 0xFF, g_follow, pl.scenery ? "found" : "none", g_dbgL.x, g_dbgL.y, g_dbgL.z, g_dbgSun ? " (sun follows the stage)" : "");
            Logf("shadow dump (stage style): slot %d, %d -> %d commands, block at #%d, %d receivers, %d tiles, %d triangles",
                 slot, count, outCount, pl.ins3d, pl.nRecv, pl.nTiles, tris);
        }
        static int logged3 = 0;
        if (logged3 < 3) {
            logged3++;
            Logf("shadow (stage style): slot %d: %d commands -> %d (%d fighters, %d receivers, %d tiles, %d triangles)", slot,
                 count, outCount, s.n, pl.nRecv, pl.nTiles, tris);
        }
        return true;
    }
    // Room for the copy plus the shadow tiles (+ the repeated state commands); at least the game's own
    // buffer size (0x200000), so a recording that ever landed here could not run past the end.
    size_t extra = size_t(pl.nTiles) * (0x18 + 4 * 0x1C) + 0x400;
    size_t cap = size_t(bytes) + extra;
    if (cap < 0x200000) cap = 0x200000;
    if (out.size() < cap) out.resize(cap);
    size_t w = Emit(buf, bytes, s, pl, out.data(), out.size());
    if (!w) return false;
    outBytes = static_cast<int>(w);
    outCount = count + (pl.first - pl.ins) + pl.nTiles;
    if (InterlockedExchange(&g_dumpReq, 0)) {
        DumpOut(out.data(), outCount, out.data() + w);
        for (int f = 0; f < s.n; f++) {
            float gx = 0, gy = 0, fx = 0, fy = 0;
            Project(pl.proj, s.f[f].x, s.f[f].floor, 0.f, &gx, &gy);
            Project(pl.proj, s.f[f].x, s.f[f].y, 0.f, &fx, &fy);
            Logf("shadow dump: fighter %d pal 0x%02X x %.1f y %.1f floor %.1f -> ground ndc %.3f,%.3f feet y %.3f",
                 f, s.f[f].pal, s.f[f].x, s.f[f].y, s.f[f].floor, gx, gy, fy);
        }
        Logf("shadow dump: slot %d, %d -> %d commands, inserted at #%d, first tile #%d, %d tiles -> logs\\cmds_shadow.txt",
             slot, count, outCount, pl.ins, pl.first, pl.nTiles);
    }
    static int logged = 0;
    if (logged < 3) {
        logged++;
        Logf("shadow: slot %d: %d commands -> %d (%d fighters, %d shadow tiles, inserted at #%d)", slot, count,
             outCount, s.n, pl.nTiles, pl.ins);
    }
    return true;
}

}  // namespace shadow
