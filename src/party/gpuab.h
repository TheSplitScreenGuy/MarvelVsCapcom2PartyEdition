// GPU A/B test (TheSplitScreenGuy 2026-12-06: "i need these custom maps to be as optimized as they can"): party.ini [debug]
// gpuAB=1 cycles the draw-thread passes through phases, 10 s each, and menuovl's GPU timer reports the GPU busy time
// per phase - what each pass costs on the GPU. -1 = no test (everything as normal).
#pragma once

namespace gpuab {
// kNoRim: the fighter shader still swapped in and the mask drawn, but no rim / normal-map / tint pass after it;
// kNoMask: the fighter shader swapped in without the mask target (and so no rim pass either) - splitting the fighter
// shaders' ~4 ms of render-thread CPU on the Deck (2026-12-19)
enum Phase { kAllOn = 0, kNoCustomStage, kNoShadows, kNoAtmos, kNoRelief, kNoThickness, kNoFighterFx, kNoRim, kNoMask, kFxOldSwap, kPhases };
inline volatile long g_phase = -1;
// passAB=1 cycles the first 9 (kAllOn..kNoMask); passAB=2 the fighter-shader set: all on, old swap, shaders off
inline constexpr int kAbSet1 = 9;
inline constexpr Phase kAbSet2[3] = {kAllOn, kFxOldSwap, kNoFighterFx};
inline volatile long g_time = 0;
inline volatile long g_cpu = 0;    // [debug] passAB=1: the same phases, 5 s each, no GPU timer; pacing logs the frame time
                                   // per phase (Deck 2026-12-19: the render thread's CPU is the limit, not the GPU)   // [debug] gpuTime=1: the per-draw GPU timer alone, nothing switched off (Deck 2026-12-20)
inline const char* Name(int p) {
    static const char* n[kPhases] = {"all on", "custom stage off", "shadows off", "atmosphere off", "relief lighting off",
                                     "thickness off", "fighter shaders off", "rim + normal-map pass off",
                                     "fighter mask off (+ rim)", "fighter shaders, old per-draw swap"};
    return p >= 0 && p < kPhases ? n[p] : "-";
}
inline bool Off(Phase p) { return g_phase == p; }
}  // namespace gpuab
