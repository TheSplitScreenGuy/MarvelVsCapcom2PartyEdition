// Per-skin sound replacements (character sounds only).
// MvC2 plays a fighter's own sounds through FUN_140609990(obj, soundNo): bank = obj+1 (character id),
// side = obj+2. A detour there looks up the fighter record on that side with that character, the skin
// it wears (skins assignment) and <paletteDir>\<CH>\sounds\<skin file>\<NN>.wav. If that file
// exists it is played with our own XAudio2 voice (one per fighter record: a new line cuts the previous
// one, like the game) and the game's sound is skipped; otherwise the original runs.
#pragma once
#include <string>

namespace sndrep {

void SetDir(const std::wstring& paletteDir);
void SetLog(void (*log)(const char*));
// Installs the detour (checks the function's bytes first). Safe to call more than once.
bool Install();
// The editor saved / deleted a clip: drop cached clips (any thread).
void Invalidate();
// Editor file name for a skin name (same rule as the editor's fileName()).
std::string SkinFileName(const std::string& name);
// Character select: the game's own cursor-move / hero-chosen sound of a side (P1 / P2 sound set), played
// now (game thread). The party select calls it when its cursors move / lock.
enum class SelectSound { Move, Pick };
void PlaySelectSound(int side, SelectSound kind);
// The game's sound-effect volume as a linear gain (music::EffectsGain: the fight's effects volume; 1 = 0 dB). Any thread.
float SeGain();

}  // namespace sndrep
