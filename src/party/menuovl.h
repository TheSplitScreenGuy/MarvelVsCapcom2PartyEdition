// Overlay on top of the collection's own frame (menus, outside MvC2): a hook on IDXGISwapChain::Present
// draws shapes and text right before the frame is shown. Coordinates are a virtual 1920x1080 canvas,
// letterboxed into the back buffer.
#pragma once
#include <cstdint>
#include <string>

namespace menuovl {

void SetLog(void (*log)(const char*));
bool Install();
// Test screenshot (editsrv POST /api/test/shot): the next presented frame (overlay included) as a PNG at `path`,
// scaled 0.05..1; no focus or visible window needed. Waits up to 3 s for a frame. err = the reason, or "WxH" on success.
bool Shot(const std::wstring& path, double scale, std::string* err);   // hooks Present (call from the watcher thread; true once done or permanently failed)

// Building a frame (game thread): Begin, any number of shapes / texts, End publishes it. Hide() clears.
void Begin();
void Rect(float x0, float y0, float x1, float y1, uint32_t argb);
// Gradients: horizontal (left -> right) and vertical (top -> bottom).
void RectH(float x0, float y0, float x1, float y1, uint32_t left, uint32_t right);
void RectV(float x0, float y0, float x1, float y1, uint32_t top, uint32_t bottom);
void Frame(float x0, float y0, float x1, float y1, float t, uint32_t argb);   // outline, thickness t
void Tri(float ax, float ay, float bx, float by, float cx, float cy, uint32_t argb);
// The same with a colour per corner (the tournament's slanted gradients).
void TriC(float ax, float ay, uint32_t ca, float bx, float by, uint32_t cb, float cx, float cy, uint32_t cc);
// Convex quad, corners in order (clockwise or counter-clockwise).
void Quad(const float* xy8, uint32_t argb);

// Pixel-font text (5x7 grid, capitals): top-left at (x, y), pixel size px. align 0 left, 1 centre, 2 right.
float Text(float x, float y, const char* s, float px, uint32_t argb, int align = 0);
float TextWidth(const char* s, float px);
// The same font as the winner screen's "nP WINS" (selui StyledText): slanted, a top -> bottom gradient, outline and extrusion.
void StyledText(float x, float y, const char* s, float px, uint32_t top, uint32_t bottom, uint32_t edge, uint32_t depth, int align = 0);

// Smooth text (a Windows UI font rendered into a texture; falls back to the pixel font if that failed).
// (x, y) = top-left of the line box, size = line height in canvas px. shadow = dark drop shadow.
float FontText(float x, float y, const char* s, float size, uint32_t argb, int align = 0, bool shadow = true);
float FontWidth(const char* s, float size);

// Anti-aliased sprites (drawn with GDI+ into the font texture), tinted with argb. Fall back to flat boxes.
enum SpriteId { kSprPadBody, kSprPadDetail, kSprKeyBody, kSprKeyDetail, kSprCircle, kSprCount };
void Sprite(int id, float x0, float y0, float x1, float y1, uint32_t argb);
// Native aspect (width / height) of a sprite.
float SpriteAspect(int id);

// Pictures: 6 slots of 256x256 RGBA (bytes R,G,B,A; nullptr = clear), handed in from the game thread and uploaded
// on the next draw; Image draws slot `slot` over the rectangle with texture coords u0,v0 (top left) .. u1,v1,
// multiplied by argb.
void SetImage(int slot, const uint32_t* rgba);
void Image(int slot, float x0, float y0, float x1, float y1, uint32_t argb, float u0 = 0, float v0 = 0, float u1 = 1, float v1 = 1);
// A picture on a convex quad, a texture coordinate per corner (clockwise); what lies outside the picture (0..1) is cut off.
void ImageQ(int slot, const float* xy8, const float* uv8, uint32_t argb);
void End();
void Hide();

}  // namespace menuovl
