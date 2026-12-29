// One-button Special / Hyper (e178) for all six players: a pad button set to the collection's action 20 (Special) or
// 21 (Hyper) plays the hero's motion. The collection does this for its own two players only.
#pragma once
#include <windows.h>
#include <cstdint>

namespace onebtn {

// Once per game step for a player steering the hero at `rec` (a character record of the live match): word = the
// player's own input word, one = their held one-button actions (input::OneButton). Returns the word to feed. Called
// again in the same frame it returns the same word.
uint32_t Filter(int player, uintptr_t rec, uint32_t word, uint32_t one, uint64_t frame);
// The player's motion is being played now (the automatic facing waits for it).
bool Playing(int player, uint64_t frame);
void SetLog(void (*log)(const char*));

}  // namespace onebtn
