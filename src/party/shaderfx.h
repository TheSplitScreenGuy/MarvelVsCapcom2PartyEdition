// In-game shaders (2026-11-24): D3D11 hooks so fighter sprite draws can use a pixel shader of our own.
//
// MvC2's renderer (MT Framework) only records draw packets; the D3D11 calls come later on its render thread.
// So the hooks sit on D3D11 itself (vtables of the device / immediate context class in d3d11.dll, patched
// through a dummy device made at DLL load, before the game creates its own):
//   - device CreateVertexShader / CreatePixelShader: the game's shader bytecode is kept (and saved once to
//     logs\shaders\) so a replacement can match the sprite shader's inputs;
//   - context PSSetShader / VSSetShader / PSSetShaderResources: the bound state is tracked;
//   - context Draw / DrawIndexed: a fighter tile draw (texture slot 0 = one of the engine textures 0x10..0x3FF)
//     can be redirected to our pixel shader.
// Ctrl+F7 logs one frame of draws (shaders, textures, fighter yes / no) to party.log.
#pragma once
#include <cstdint>
struct ID3D11DeviceContext;
struct ID3D11RenderTargetView;

namespace shaderfx {

void SetLog(void (*log)(const char*));
bool Install();                 // early (DLL load): dummy device -> vtable hooks
void UpdateFighterTiles();      // game thread, every frame: the D3D views of engine textures 0x10..0x3FF
void RequestTrace();            // log the next frame's draws
void DumpMemoryShaders();       // save every DXBC blob found in memory (Ctrl+Shift+F7)
void OnPresent();               // from the Present hook: frame boundary
// passAB table: the draw hooks' CPU ms a frame for one step (rim, swap in, our draws, other draws, swap out, waits); resets it
bool TakeHookTimes(int phase, double out[6]);   // [5]: ms in calls that can wait for the GPU
// The D3D context (an ID3D11DeviceContext*, not referenced) the calling thread last drew on, or null. The game's draw
// thread records on deferred contexts played back later, so copies made "after a draw" must go on this context
// (monitors.cpp, 2026-12-16).
void* LastDrawContext();
// Two monitors, draw thread: keeps the camera + lights of the match just drawn for the lighting pass at marker k (-1 = the
// main screen's match, drawn last).
void KeepLightView(int k);
// Command-list playbacks (ExecuteCommandList on the immediate context): how many so far, the thread of the last one,
// and a callback right after each (render thread; the count so far).
long ExecCount();
long DrawCount();   // D3D draw calls so far (all threads)
unsigned long ExecThread();
void SetAfterExec(void (*fn)(long n));
// Two monitors: fn runs on the render thread at simul.cpp's 1x1 marker viewport at (7 + 2k, 7), k = 0..3. ctx: the
// game's immediate context, hooked now if it isn't yet.
// bind: called with each render target view the game binds (first slot), before it is bound.
void SetViewportMarker(void (*fn)(ID3D11DeviceContext*, int k), void (*bind)(ID3D11RenderTargetView*), ID3D11DeviceContext* ctx);
// GPU frame timer (menuovl): g_onExec(ctx, false) runs right before each ExecuteCommandList on the immediate context,
// g_onExec(ctx, true) right after it - menuovl brackets each command list with GPU timestamps.
extern void (*g_onExec)(void* ctx, bool after);
// (old, unused) first-draw mark:
extern volatile long g_firstDrawWanted;
extern void (*g_onFirstDraw)(void* ctx);
// Draw thread (customstage, every frame its stage is drawn): the fighters' colour x lerp(1, rgb, amount) x (1 + glow)
// (rgb 0..1, amount 0..1, glow 0..1). Lapses 250 ms after the last call.
void SetFighterTint(float r, float g, float b, float amount, float glow);
// Draw thread (atmos rewrite, every frame): the effect-colour masks of this frame's mixed tiles (fxcolors.h); a tile
// marked 0x40 + row * 2 (+1 facing right) draws its colours with bit c of rows[row] set as effects (not fighter).
void SetFxRows(const uint16_t* rows, int n);
// Draw thread (atmos rewrite, every frame of a Boss Clash): feet x, y and one sprite texel's width, height in NDC, armor, crack, grow, flash.
void SetBossGlass(const float v[11]);
void SetEnabled(bool on);       // party.ini [gfx] shaders, editor toggle
bool Enabled();
// Fighter lighting: 0 rim glow along the lower edges, 1 normal maps (screen-space, normal_pass.hlsl).
// party.ini [gfx] fighterLight; editor Game settings dropdown.
void SetLightMode(int mode);
int LightMode();
// Normal-map smoothing 0..100 % (normals measured over 1..4 sprite texels). party.ini [gfx] normalSmooth.
void SetNormalSmooth(int pct);
// Draw thread, every frame: the Hero Clash zoom-out factor (1 = none); sprites are 1/zoom as big on screen.
void SetSpriteZoom(float zoom);
// Game thread, every frame the Hero Clash panel is drawn: no fighter lighting below this NDC y (its top edge).
void SetClipBelow(float ndcY);
int NormalSmooth();
// Rim glow style: 1 bold (wider side glow + brighter lava, default), 0 classic (the first lava rim).
// party.ini [gfx] rimStyle; editor Game settings dropdown.
void SetRimStyle(int style);
int RimStyle();
void SetDebug(int mode);        // party.ini [gfx] shaderDebug: 1 marked fighter pixels magenta, 2 rim amount
void SetActive(bool on);        // game thread: in a Party Edition match (else nothing is redirected)
void SetSession(bool on);       // a Party Edition session runs (menus too): GPU overlap; off = the game's own GPU timing

}  // namespace shaderfx
