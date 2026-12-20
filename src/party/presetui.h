// Presets panel on the party character select (state: vsel::Panel, list: presets.h). Drawn by selui::Draw
// after the cursors (overlay state already restored), in MvC2 frame NDC of the current match.
#pragma once

namespace presetui {

// boost > 1: a Simultaneous split cell (drawn at about half size): fewer, larger rows.
void Draw(float boost);

}  // namespace presetui
