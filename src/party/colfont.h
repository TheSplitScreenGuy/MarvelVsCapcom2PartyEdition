// The collection's own UI font, read at run time from the player's install (no game data is shipped):
// nativeDX11x64\arc\pc\msg.arc -> ui\0_system\00_font\Font_jpn (.gfd glyph table, also the Latin font)
// + Font_jpn_00..07_ID_HQ (.tex, 1024-wide BC7 sheets). See NOTES.md "Collection font".
#pragma once
#include <cstdint>
#include <vector>

namespace colfont {

struct Glyph {
    bool ok = false;
    float w, h, xo, yo, adv;   // pixels at the font's native size (line height lineH)
    int sheet;                 // 0..sheets-1
    float x, y;                // top-left on the sheet (pixels)
};

struct Font {
    float lineH = 0;
    Glyph glyph[128];                        // ASCII only
    std::vector<std::vector<uint8_t>> bc7;   // per sheet: BC7 blocks, 1024 x rows[i]
    std::vector<int> rows;
};

// Loads once (thread-safe); nullptr if anything is missing or unexpected (callers fall back).
const Font* Get();
void SetLog(void (*log)(const char*));

}  // namespace colfont
