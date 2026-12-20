// Hit / hurt box edits (editor Moves page). Per character: <palettes>\<CH>\boxes\edits.json =
//   {"rec": "<hex: the whole box record table>", "geo": "<hex: the whole box shape table>",
//    "steps": [[animOffset, record], ...]}
// The editor sends whole tables: original entries (edited in place) + entries it appended (a step's own copy when
// it gets boxes of its own). Fighters of that character then use our copies: +0x1C8 (records) / +0x1D0 (shapes)
// point at them, and +0x1C0 at a copy of the animation block with those steps' record numbers (u16 at step +0x12)
// changed - swapped in by skins.cpp ApplyGraphics, like a skin's blocks. The game's files aren't touched.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace boxedit {

void SetDir(const std::wstring& paletteDir);   // once; loads every character's boxes.json
void Reload(int ch);                           // after the editor saved / reverted it

// Our blocks for character ch (null = no edits). anim: the animation block the fighter would use (the game's or a
// skin's copy) -> a copy of it with the edited steps (cached per source block).
const uint8_t* Records(int ch);
const uint8_t* Shapes(int ch);
const uint8_t* Anim(int ch, const uint8_t* src, size_t srcSize);
bool Has(int ch);
bool Any();                                    // some character has edits
bool IsOurs(uintptr_t p);                      // a block address this module handed out

}  // namespace boxedit
