// Boss Clash: the boss's armor as a crystal (Core, a render of our own 3D model; picked by TheSplitScreenGuy 2026-12-30).
// Textured quads ignore texture alpha here (prim 0x4000), so the crystal is painted on top of what lies under it and drawn as one patch.
#pragma once
#include "gfx.h"

namespace crystal {

struct Look {
    int cell = 0;              // 0..3 wear, 8..23 frames of the return (row * 8 + column of the sheet)
    int pieces = 0, gone = 0;  // breaks by hypers: cut into this many pieces (2..5) instead of `cell`, the first `gone` knocked out (clockwise from the top)
    int fly = 0;               // 1..18: the last one knocked out is this far on its way out
    bool empty = false;        // the dark shape behind it
    int from = 0;              // rows of the cell above this one (0..256) show no crystal (breaks by damage: drained)
    uint32_t body = 0, line = 0;   // ARGB: the body's colour; the level line (0 = none)
    bool operator==(const Look& o) const { return cell == o.cell && pieces == o.pieces && gone == o.gone && fly == o.fly && empty == o.empty && from == o.from && body == o.body && line == o.line; }
};
// Decodes the sheet on its own thread at the first call; true once it is there.
bool Ready();
// Texels a side the patch should have for the window's size (64, 128 or 256).
int Size();
// under: 256 x 256, rows bottom-up, what lies under the cell. out: size x size, bottom-up, the crystal on it.
void Paint(const Look& l, const gfx::Image& under, int size, gfx::Image* out);

}  // namespace crystal
