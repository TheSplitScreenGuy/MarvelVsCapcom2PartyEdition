// Presets panel on the party character select (state: vsel::Panel, list: presets.h). Drawn by selui::Draw
// after the cursors (overlay state already restored), in MvC2 frame NDC of the current match.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "presets.h"

namespace presetui {

// boost > 1: a Simultaneous split cell (drawn at about half size): fewer, larger rows.
void Draw(float boost);
// A pick's idle pose (first frame of the stand animation in its colours), cropped: RGBA (R low byte), rows top-down; nullptr = none.
const std::vector<uint32_t>* IdlePose(const presets::Pick& q, int* w, int* h);
std::string SkinName(const presets::Pick& q);   // "HP COLOUR", the skin's name, "... (MISSING)"

}  // namespace presetui
