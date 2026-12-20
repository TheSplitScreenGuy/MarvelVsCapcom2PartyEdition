// Overlay drawing through the game's own draw-command recorder (FUN_140048370), called from the MvC2
// render callback after the original render has recorded the frame. Coordinates are normalised device
// coordinates of the MvC2 frame: x -1 (left) .. +1 (right), y +1 (top) .. -1 (bottom).
#pragma once
#include <cstdint>

namespace overlay {

// Depth value written into overlay vertices (0 = nearest).
void SetZ(float z);

// Records a render-pass state command (FUN_1400483C0(0, &mode, 4)), as the frame submit does before
// each group of render lists (modes seen: 2, 3, 0).
void SetPassMode(int mode);

// Axis-aligned filled quad, colour ARGB.
void Quad(float x0, float y0, float x1, float y1, uint32_t argb);

// Axis-aligned quad with a vertical gradient: top edge colour, bottom edge colour (ARGB, interpolated).
void QuadV(float x0, float y0, float x1, float y1, uint32_t topArgb, uint32_t bottomArgb);

// Arbitrary quad (4 corners, clockwise from top-left), colour ARGB.
void Quad4(const float* xy8, uint32_t argb);

// FUN_140844320(a, b): the sprite drawer's blend/state call (state command 2 = (a ? 0 : 0x10000) | b << 17).
void SetBlend(int a, int b);

// State command 9 = PowerVR list type (0 opaque, 2 translucent, 4 punch-through), as the polygon
// drawer FUN_1408482A0 sets it per strip group.
void SetListType(int type);

// State command 8 = blend-state object (consumer FUN_140070940: 1..5, 10, 11; anything else = default).
// The render lists use 1 (normal), 2 (pass 3 translucent), 5, 10 (list mode 2).
void SetBlendState(int which);

// State command 1 = pixel shader variant (0 default, 1, 7, 0x11, 0x12, 0x16, 0x19, 0x22, 0x32).
void SetShader(int which);

// FUN_140844220((src << 4) | dst): PowerVR blend factors (0 zero, 1 one, 2 other colour, 3 inv other,
// 4 src alpha, 5 inv src alpha, 6 dst alpha, 7 inv dst alpha). The sprite stream defaults to 4/5.
void SetBlendFunc(int src, int dst);

// Raw access: record a state command / a draw exactly as the game does (used to re-emit copies of
// game geometry such as the 3D tag ring).
void RawState(uint32_t kind, const void* data, uint32_t size);
void RawDraw(uint32_t prim, const void* verts, uint32_t stride, uint32_t count, uint32_t tex);

// Textured quad (whole texture) from top-left (x0, y0) to bottom-right (x1, y1); argb multiplies.
void TexQuad(float x0, float y0, float x1, float y1, uint32_t tex, uint32_t argb);

// Part of a texture: u 0..1 left..right, v as stored (textures are bottom-up: v = 1 is the image's top row).
void TexQuadUV(float x0, float y0, float x1, float y1, uint32_t tex, uint32_t argb, float u0, float vTop, float u1,
               float vBottom);

// Textured quad with arbitrary corners xy8 = TL, TR, BR, BL of the image (e.g. rotated).
// Note: this path ignores texture alpha (only vertex alpha blends) - use premultiplied art + additive.
void TexQuad4(const float* xy8, uint32_t tex, uint32_t argb);

}  // namespace overlay
