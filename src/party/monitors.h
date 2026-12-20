#pragma once
// Simultaneous on 2 monitors (TheSplitScreenGuy 2026-12-15; Versus Settings "Screens: 2 Monitors"): the game window stays on its
// monitor and shows match 1; a borderless window of the mod's own on the other monitor shows the other matches
// (2 matches: match 2 full; 3 matches: matches 2 and 3 side by side). Before the split runs it shows a placeholder
// picture, after the game ends (one match on screen again) a copy of the main screen (victory screen on both).
//
// How: while the split draws (simul.cpp, draw thread), each second-screen match is drawn at full size into the
// game's render target and its game rect is copied into a texture of ours (CopyMatch) before the next match draws;
// match 1 is drawn last, so the game's own composite shows it as a normal single match. At Present (menuovl's hook)
// the textures are drawn into our window's own swap chain on the game's device.
#include <cstdint>
struct IDXGISwapChain;

namespace monitors {
void SetLog(void (*log)(const char*));
// party.ini [monitors]: enabled (default 1), placeholder picture names, layout of 2 matches on one monitor.
void Configure(bool enabled, int layout3);
// Game thread: is the 2-monitor mode wanted for the current launch (Party Simultaneous with Screens >= 2) and
// are 2+ monitors attached? Shows / hides our window (no focus taken).
void Update(bool wanted, int matches);
// Draw thread (simul): the split should draw per monitor now (wanted, window up, textures possible).
bool SplitOn();
// Which screen (0 = the game's, 1 = ours) match m of n is on, and its place on that screen.
int ScreenOf(int m, int n);
// Draw thread, right after match m was drawn at full size: copies the render target's game rect (x0, y0, x1, y1).
// gameCtx: the game's own context object (draw hook's ctx); the D3D context it records on is found in it.
void CopyMatch(int m, const int* gameRect, uintptr_t gameCtx);
// Draw thread: the frame's split passes are done (matches not copied this frame keep their last picture).
void EndSplitFrame(int matches);
// Present hook (render thread, before the game's Present): draws and presents our window.
void OnPresent(IDXGISwapChain* sc);
// Our own swap chain (the Present hook sits on the shared vtable: it must pass ours straight through).
// Render thread, right after the game's own Present returned: present screen 2's frame drawn in OnPresent.
void AfterPresent();
// Draw thread, inside a match draw (after a clear): remembers the game's render target for CopyMatch.
void NoteTarget();
// Draw thread: the game's render-target object (simul's draw hook rt) and its size.
void NoteTargetObject(uintptr_t obj, int w, int h);
bool Ours(IDXGISwapChain* sc);
// The other screen's state, for the log / tests: 0 off, 1 placeholder, 2 matches, 3 mirror.
int State();
}
