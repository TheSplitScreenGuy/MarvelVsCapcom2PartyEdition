// Changed animations: a fighter gets our own copy of the character's animation block (+0x1C0) in which one table
// entry points at a new script appended to the end. The game picks and plays it with its own rules (movement,
// interrupts, box records per step), so no game code or file is touched. Swapped in by skins.cpp ApplyGraphics.
// First use: Abyss 1 walk back. The game has the state and speed for it, but its script (group 0, anim 3) is one
// standing frame; ours is his walk forward (anim 2) in reverse,
// timed so the planted foot stays put. Every offline Abyss 1 has it, the CPU's too. Research: dumps\abyss-walkback\NOTES.txt.
#pragma once
#include <cstddef>
#include <cstdint>

namespace animedit {

bool Has(int ch);                                 // this character has changed animations
// src / srcSize: the block the fighter would use (a skin's or boxedit's copy); src null = the game's file.
// srcSize 0 with a src = same size as the game's file. Cached per source block; null = couldn't be built.
const uint8_t* Anim(int ch, const uint8_t* src, size_t srcSize);
bool IsOurs(uintptr_t p);                         // a block address this module handed out
// script lies in the part of our block that the game's own block doesn't have: don't take the block away now.
bool InTail(uintptr_t block, uintptr_t script);

}  // namespace animedit
