// Character select sphere: party colours + disco beams (TheSplitScreenGuy 2026-12-16 / 2026-12-18; Party Edition only).
// The wireframe sphere behind character select slowly shifts through the colour wheel, and a disco ball above it
// throws slow turning light beams that are drawn under all the select UI (tiles, cards, panels).
// Setting: party.ini [select] sphereFx = 1 (default on); editor Game settings "Party select sphere".
#pragma once
#include <cstdint>
#include <vector>

namespace selfx {

void SetLog(void (*log)(const char*));
bool Enabled();
void SetEnabled(bool on);
// Game thread, every step: on while a Party Edition character select is open.
void SetActive(bool on);
// Draw thread (party.cpp RewriteChain, first): the select frame with the tint and the beams. false = untouched.
bool Rewrite(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes, int& outCount);
// [debug] <game>\selfx_dump.flag: the next select frame's commands go to logs\cmds_select.txt (the flag is removed).
void SetGameDir(const wchar_t* dir);

}  // namespace selfx
