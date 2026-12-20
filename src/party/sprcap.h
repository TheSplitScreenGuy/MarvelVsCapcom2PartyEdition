// Fighter sprite capture -> animated select previews.
//
// In a match, MvC2 draws each fighter as ~30 prim-0x4000 quads, one per 32x32 tile; texture word =
// (palette id << 16) | tile id (0x10..0x1CF). Tiles (4bpp paletted, fmt 0x502, 0x200 bytes, PowerVR
// twiddled) are uploaded through the texture update queue only when they change, so we keep a shadow copy
// of every tile. Palettes are engine textures (256x1 RGBA) in table app+0xD8500
// (index = (pal - 1 + bank*0x40) & 0xFF, bank = [app+0xD8D00] != 0). Texel row = v*32 (no flip).
// Composing at texel scale: 192 px per NDC unit horizontally, 112 vertically.
//
// Idle capture: while a match runs, each side's point character that has no cached idle yet is recorded
// for a few seconds once it stands still; identical frames are merged and the repeating cycle is kept.
// Cache: <dir>\<char id>.idl (see sprcap.cpp for the format).
#pragma once
#include <cstdint>
#include <string>
#include "gfx.h"

namespace sprcap {

void SetCacheDir(const std::wstring& dir);

// Before the original render (the frame submit drains the queue): shadow tile uploads.
void BeforeRender();

// After the original render. fight = a match is running; pointChar[side] = point character id or -1.
void AfterRender(bool fight, const int* pointChar, void (*log)(const char*));

void RequestDebugCapture();   // F7: compose the current frame of both fighters -> logs\spr_*.bmp

// ---- Playback ----
struct Idle {
    bool ok = false;
    bool facesRight = true;            // as captured
    std::vector<gfx::Image> frames;    // distinct images, RGBA, top-down
    std::vector<uint8_t> seq;          // per game frame of one cycle: image index
    std::vector<int> ax, ay;           // per game frame of one cycle: anchor (feet centre) inside the image
};

// Cached idle of a character (loaded from disk on first use). nullptr if none.
const Idle* GetIdle(int charId);

}  // namespace sprcap
