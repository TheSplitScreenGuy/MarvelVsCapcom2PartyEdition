#pragma once
// Frame pacing log (TheSplitScreenGuy 2026-12-06, watching an Ashen Crown test: "definitely not doing 60fps ... stutters throughout"
// while perf: said 60 frames/s - that counts our draw hook, not what reaches the screen). Every 10 s in a match:
// presents a second, the worst gap between Presents and how many went over 20 / 25 ms, and per shown frame how far the
// game had stepped since the last shown one: +0 = the same picture shown again (a hitch), +2 or more = game frames
// never shown (a jump). A smooth 60 is all +1. party.cpp has the counting; menuovl's Present hook calls OnPresent.
#include <cstdint>

namespace pacing {
void OnPresent();                // render thread, every real Present
void AfterPresent(double insideMs);   // ms the real Present took (2026-12-20 Deck speed work: waiting on the GPU / vsync
                                      // shows here; the render thread's own CPU work is the gap minus this)
void OnDraw(uint64_t gameStep);  // render thread, every main-slot frame through the draw chain
}  // namespace pacing
