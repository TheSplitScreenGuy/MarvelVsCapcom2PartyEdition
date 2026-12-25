// MvC2 sprite data straight from the game's files in memory (see NOTES.md "Sprite data reverse engineering").
// Character c: data file 0xD1 + c (graphics / frames / palettes), animation file 0x10C + c (scripts).
// File table: gfx[0] + 8 + id*8 = {u32 offset, u32 size}, data = gfx[0] + offset (gfx = [0x142EF0AB0]).
#pragma once
#include <cstdint>
#include <vector>
#include "gfx.h"

namespace sprdata {

struct Step { int frame, dur; };

// Animation (group, anim) of character c as frame/duration steps (command steps skipped). *loops = the
// script jumps back into itself. Returns false if unavailable.
bool GetAnim(int ch, int group, int anim, std::vector<Step>* steps, bool* loops);

// Renders frame `frame` of character c with colour set `set` (0..5) into img (resized to w x h, RGBA as
// gfx::Image, transparent background) with the character's origin (feet) at (ox, oy). Faces right.
bool RenderFrame(int ch, int frame, int set, gfx::Image* img, int w, int h, int ox, int oy);

// Copies game file `id` (from the in-memory file table) into out. False if unavailable.
bool FileBytes(int id, std::vector<uint8_t>* out);

// Size of game file `id` (0 if unavailable).
uint32_t FileSize(int id);

// Copies the exe's tile-order tables: 8 wide-part tables (0x140A75020) then 8 tall-part tables
// (0x140A75130), 512 bytes each (x, y pairs).
bool TileTables(uint8_t out[2 * 8 * 512]);

// Character names by id 0x00..0x3A.
const char* CharName(int ch);

// Number of built-in colour sets (one per confirm button): 6.
constexpr int kColorSets = 6;

// Palette `pal` (0..7) of colour set `set` of character c as 16 ARGB colours (0xAARRGGBB, colour 0 =
// transparent). Returns false if unavailable.
bool GetPalette(int ch, int set, int pal, uint32_t out[16]);

// Palette number `index` (absolute: set * 8 + pal, 48+ = extras) as stored (ARGB4444).
bool GetPaletteRaw(int ch, int index, uint16_t out[16]);

// Index of the first palette (>= from) in character ch's palette table (the 48 built-in ones, then the extras
// the game animates with: shine sweeps, fades, glows) whose colours 1..15 equal pal's, or -1. Game thread.
int FindTablePalette(int ch, const uint16_t pal[16], int from = 0);

// Pixel edits of one graphics piece: (x, y, colour) triples in the piece's own coordinates
// (x 0..usedW-1, y 1..usedH as the editor shows them; colour 0 = transparent).
struct PieceEdit { int gi; std::vector<int> xyc; };

// A redrawn frame: w x h canvas whose top-left is (x0, y0) relative to the character's origin (feet);
// px = palette row << 4 | colour (0 = transparent).
// keep = "keep direction" boxes (x, y, w, h each, in canvas pixels): text / signs that must not mirror. The game stores
// sprites facing left and flips them when the fighter faces right. A box holds its text as it must look facing right (the editor's "Face right" view); facing left the box is mirrored in place (see frmLeft), so it reads the same both ways.
struct FrameRedraw { int frame, x0, y0, w, h; std::vector<uint16_t> px; std::vector<int> keep; };

// A skin's own copies of the graphics block (table at offset 0: what a fighter's +0x1A8 points at) and
// of the frame block (frame table at offset 0: +0x1B0). Empty frm = the character's own frames.
// anm: copy of the animation block (+0x1C0) when redrawn pre-cached frames had to move: those get new
// frame numbers past the end of the frame table and the script steps showing them point there with the
// pre-cache flag (0x8000) cleared, so the game draws them like any other frame. Durations are untouched.
struct SkinData {
    std::vector<uint8_t> gfx, frm, anm;
    std::vector<uint8_t> frmLeft;            // frm for a fighter facing left: keep-direction boxes mirrored in place
                                              // (no game flip that way). Empty = no boxes: always frm
    std::vector<std::pair<int, int>> moved;   // pre-cached frame -> its redraw's new frame number
    int editedPieces = 0, redrawnFrames = 0, newPieces = 0, movedSteps = 0;
};

// Builds the skin's graphics (piece edits re-encoded and appended; redrawn frames cut into new 32x32
// pieces, one per palette row per cell) and, if any frame is redrawn, a frame block whose redrawn frames
// list the new pieces. Redraws of pre-cached frames are dropped if they would overflow the game's
// pre-cache (log explains). False if the character's data is unavailable.
bool BuildSkin(int ch, const std::vector<PieceEdit>& edits, const std::vector<FrameRedraw>& redraws, SkinData* out,
               void (*log)(const char*));

// RenderFrame with the fighter's 8 palettes replaced by `pals` (ARGB4444, e.g. a custom palette) and,
// if a skin is given, its graphics / frames taken from it.
bool RenderFrameWith(int ch, int frame, const uint16_t (*pals)[16], gfx::Image* img, int w, int h, int ox, int oy,
                     const SkinData* skin = nullptr);

// Number of frames (0..n-1) the game pre-caches at match load for character ch (exe table 0x140A75240).
int PrecachedFrames(int ch);

// Address of character ch's graphics table in the game's memory (what a fighter's +0x1A8 holds), or 0.
uintptr_t GraphicsTable(int ch);

}  // namespace sprdata
