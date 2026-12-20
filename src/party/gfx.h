// Texture helpers for party mode: read back / write engine textures through Direct3D 11.
// Must be called on the game thread (inside the MvC2 step), where the game itself uploads textures.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct ID3D11Device;

namespace gfx {

struct Image {
    uint32_t width = 0, height = 0;
    std::vector<uint32_t> px;  // R8G8B8A8 as stored (byte order R,G,B,A)
};

// Engine texture object for a texture id (0..0xFFF), or nullptr.
void* EngineTexture(uint32_t id);

// Creates an empty engine texture in a free id slot (FUN_140048460 with no source data; the engine
// allocates an R8G8B8A8 texture). Returns the existing object if the slot is taken. Fill it with Write.
void* CreateTexture(uint32_t id, uint32_t w, uint32_t h);

// Re-uploads an existing engine texture from game-format source data (FUN_140048910 -> convert, e.g.
// fmt 0x300 = VQ). Returns false on fault.
bool Upload(uint32_t id, uint32_t w, uint32_t h, uint32_t fmt, const void* src);

// Reads an engine texture (R8G8B8A8, or 16-bit B4G4R4A4 / B5G5R5A1 / B5G6R5 converted) into img.
// Returns false if unsupported/unavailable. LastFormat() = DXGI format of the last texture looked at.
bool Read(void* engineTex, Image* img);
int LastFormat();

// Writes img back into the engine texture (same size/format).
bool Write(void* engineTex, const Image& img);
// Writes rows y0 .. y0 + rows of img (2026-12-18, Danger Room preload: a big page spread over frames). Returns the
// next row (img.height = done), or kWriteFailed. A dynamic texture can only be written whole: done in one call.
constexpr uint32_t kWriteFailed = 0xFFFFFFFFu;
uint32_t WriteRows(void* engineTex, const Image& img, uint32_t y0, uint32_t rows);

// Copies the GPU contents of one engine texture into another of the same size and format
// (CopyResource, or a staging copy + Map for dynamic textures). Game thread only.
bool CopyContents(void* dstTex, void* srcTex);

// The D3D11 device an engine texture lives on (AddRef'd), or nullptr.
::ID3D11Device* D3DDevice(void* engineTex);

// ---- extended texture ids (0x1000..0xFFFE) -----------------------------------------------------------------
// The engine's table holds ids 0..0xFFF, but its getter FUN_14004a950 (only called by the draw-command executor,
// with the command's full 16-bit id) has no range check. InstallExt replaces it so ids 0x1000..0xFFFE come from
// the mod's own table (a missing one draws white). Objects for it are made outside the engine table.
constexpr uint32_t kExtFirst = 0x1000, kExtEnd = 0xFFFF;   // [first, end)
bool InstallExt();                      // once; true when the hook is in (game thread, after the exe is unpacked)
bool ExtReady();
void* ExtTexture(uint32_t id);          // nullptr outside the range / unset
void SetExt(uint32_t id, void* obj);    // one aligned pointer store (the draw thread reads the table)
// An R8G8B8A8 engine texture object of its own (not in any table): made through the free id `scratch`, whose slot
// is emptied around FUN_140048460 and put back. Fill it with Write.
void* CreateLoose(uint32_t w, uint32_t h, uint32_t scratch);
// Releases an ext id's object a few frames later (its table entry cleared first), when the draw thread isn't drawing:
// PumpExt once a game frame. `scratch` as for CreateLoose.
void QueueExtRelease(uint32_t id);
void PumpExt(bool drawing, uint32_t scratch);

// Saves an image as a 32-bit BMP (with alpha) for inspection.
bool SaveBmp(const std::wstring& path, const Image& img);

}  // namespace gfx
