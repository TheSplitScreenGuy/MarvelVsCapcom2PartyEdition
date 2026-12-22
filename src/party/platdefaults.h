#pragma once
// Per-platform defaults for the [debug] render switches. 2026-12-21 (TheSplitScreenGuy: "those performance options should be
// enabled by default" - 3-match Simultaneous ran a little better with them on): the newer, faster paths are the default
// on Windows too, as on the Steam Deck. Before (2026-12-20, TheSplitScreenGuy: "Lets keep the current ini the
// default for pc, and steamdeck build leave as is"). On Windows the old paths are the default (an after-image on
// fighter sprites with shaders on looked a little better with them); under Wine / Proton (Steam Deck) the newer,
// faster paths stay on. An explicit party.ini [debug] value wins on both.
#include <windows.h>

namespace plat {
inline bool OnWine() {
    static const int v = [] {
        HMODULE n = GetModuleHandleW(L"ntdll.dll");
        return (n && GetProcAddress(n, "wine_get_version")) ? 1 : 0;
    }();
    return v != 0;
}
// Default values, as party.ini would spell them.
inline int DefNoMerge()    { return 0; }     // stage / chain draw merging (1 = off)
inline int DefGpuOverlap() { return 1; }     // answer the game's GPU-timing polls at once
inline int DefMaskUnbind() { return 0; }     // 1 = unbind the fighter mask before every other draw (old)
inline int DefMrtToggle()  { return 0; }     // 1 = bind / unbind the mask around each swapped draw (old)
}  // namespace plat
