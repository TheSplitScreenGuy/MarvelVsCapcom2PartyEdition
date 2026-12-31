// Boss Clash: the boss's super armor bursts like a pane of glass (TheSplitScreenGuy 2026-12-30: "a 3D glass effect that shatters off
// of him"). The pane has the outline of the sprite's tiles; its pieces fly off, spin in 3D, catch the light, bounce once and fade.
// Everything in the fight's world units; game thread only.
#pragma once
#include <cstdint>

namespace glassfx {

// rects = n boxes x0 y0 x1 y1 (the body's tiles), floorY = where pieces land, size = the boss's scale, rgb = the armor's colour.
void Burst(const float* rects, int n, float floorY, float size, uint32_t rgb);
void Step();    // one frame
void Clear();
int Count();    // pieces still in the air
// World to screen: ndc = (w - cam) * k + b.
struct View { float camX, camY, kx, ky, by; };
void Draw(const View& v);

}  // namespace glassfx
