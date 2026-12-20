// Stage selector panel on the party character select (state: vsel::Stage, list: stages.h). Drawn by
// selui::Draw after the presets panel, in MvC2 frame NDC of the current match. Thumbnails come from
// <game>\party_stages\stage_XX.bmp (XX = stage id in hex, 24/32-bit BMP, any size; scaled to 256x144);
// a stage without one shows its name on a plain plate.
#pragma once
#include <string>

namespace stageui {

void SetDir(const std::wstring& gameDir);
void SetLog(void (*log)(const char*));
// boost > 1: a Simultaneous split cell (drawn at about half size): larger text.
void Draw(float boost);
// "MATCH 1 IS CHOOSING THE STAGE" plate of Simultaneous cells 2 / 3 (drawn before the skin panels).
void DrawWaiting(float boost);

}  // namespace stageui
