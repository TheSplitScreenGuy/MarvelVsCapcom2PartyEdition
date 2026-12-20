#include "overlay.h"

namespace overlay {
namespace {

// FUN_140048370(prim, verts, stride, count, texId, p6, p7): records a draw into the frame's command
// buffer (only while recording is enabled for the frame). The frame-submit's own background quad uses
// prim 0x4000 (4-vertex strip), stride 0x1C, texture 0xFFFF (none).
using DrawFn = void (*)(uint32_t prim, const void* verts, uint32_t stride, uint32_t count,
                        uint32_t tex, uint32_t p6, uint32_t p7);
const DrawFn kDraw = reinterpret_cast<DrawFn>(0x140048370);

// FUN_1400483C0(kind, data, size): records a state/constant command.
using StateFn = void (*)(uint32_t kind, const void* data, uint32_t size);
const StateFn kState = reinterpret_cast<StateFn>(0x1400483C0);

float g_z = 1.f;

struct Vtx {          // 0x1C bytes, as built by the textured sprite drawer FUN_1408458B0
    float x, y, z;    // NDC
    float u, v;       // texture coords (textures are stored bottom-up: v = 1 is the image's top)
    uint32_t argb;    // colour (multiplies the texture)
    uint32_t offset;  // offset colour (added)
};
static_assert(sizeof(Vtx) == 0x1C, "vertex size");

}  // namespace

void SetZ(float z) { g_z = z; }

void SetPassMode(int mode) { kState(0, &mode, 4); }

void SetBlend(int a, int b) { reinterpret_cast<void (*)(int, int)>(0x140844320)(a, b); }

void SetListType(int type) { kState(9, &type, 4); }

void SetBlendState(int which) { kState(8, &which, 4); }

void RawState(uint32_t kind, const void* data, uint32_t size) { kState(kind, data, size); }

void RawDraw(uint32_t prim, const void* verts, uint32_t stride, uint32_t count, uint32_t tex) {
    kDraw(prim, verts, stride, count, tex, 0, 0);
}

void SetShader(int which) { kState(1, &which, 4); }

void SetBlendFunc(int src, int dst) {
    reinterpret_cast<void (*)(uint32_t)>(0x140844220)(((src & 7) << 4) | (dst & 7));
}

void Quad4(const float* p, uint32_t argb) {
    // Strip order: top-left, bottom-left, top-right, bottom-right (as the background quad).
    Vtx v[4] = {
        {p[0], p[1], g_z, 1.f, 0, argb, 0},  // TL
        {p[6], p[7], g_z, 1.f, 0, argb, 0},  // BL
        {p[2], p[3], g_z, 1.f, 0, argb, 0},  // TR
        {p[4], p[5], g_z, 1.f, 0, argb, 0},  // BR
    };
    kDraw(0x4000, v, sizeof(Vtx), 4, 0xFFFF, 0, 0);
}

void TexQuad4(const float* p, uint32_t tex, uint32_t argb) {
    // p = TL, TR, BR, BL corners of the image; strip order TL, BL, TR, BR.
    Vtx v[4] = {
        {p[0], p[1], g_z, 0.f, 1.f, argb, 0},  // TL
        {p[6], p[7], g_z, 0.f, 0.f, argb, 0},  // BL
        {p[2], p[3], g_z, 1.f, 1.f, argb, 0},  // TR
        {p[4], p[5], g_z, 1.f, 0.f, argb, 0},  // BR
    };
    kDraw(0x4000, v, sizeof(Vtx), 4, tex, 1, 0);
}

void TexQuad(float x0, float y0, float x1, float y1, uint32_t tex, uint32_t argb) {
    Vtx v[4] = {
        {x0, y0, g_z, 0.f, 1.f, argb, 0},  // TL
        {x0, y1, g_z, 0.f, 0.f, argb, 0},  // BL
        {x1, y0, g_z, 1.f, 1.f, argb, 0},  // TR
        {x1, y1, g_z, 1.f, 0.f, argb, 0},  // BR
    };
    kDraw(0x4000, v, sizeof(Vtx), 4, tex, 1, 0);
}

void TexQuadUV(float x0, float y0, float x1, float y1, uint32_t tex, uint32_t argb, float u0, float vTop, float u1,
               float vBottom) {
    Vtx v[4] = {
        {x0, y0, g_z, u0, vTop, argb, 0},     // TL
        {x0, y1, g_z, u0, vBottom, argb, 0},  // BL
        {x1, y0, g_z, u1, vTop, argb, 0},     // TR
        {x1, y1, g_z, u1, vBottom, argb, 0},  // BR
    };
    kDraw(0x4000, v, sizeof(Vtx), 4, tex, 1, 0);
}

void Quad(float x0, float y0, float x1, float y1, uint32_t argb) {
    float p[8] = {x0, y0, x1, y0, x1, y1, x0, y1};
    Quad4(p, argb);
}

void QuadV(float x0, float y0, float x1, float y1, uint32_t top, uint32_t bottom) {
    Vtx v[4] = {
        {x0, y0, g_z, 1.f, 0, top, 0},     // TL
        {x0, y1, g_z, 1.f, 0, bottom, 0},  // BL
        {x1, y0, g_z, 1.f, 0, top, 0},     // TR
        {x1, y1, g_z, 1.f, 0, bottom, 0},  // BR
    };
    kDraw(0x4000, v, sizeof(Vtx), 4, 0xFFFF, 0, 0);
}

}  // namespace overlay
