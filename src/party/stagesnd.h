// Custom stage sounds (TheSplitScreenGuy 2026-12-07: "thunder with the lightning, the fire crackling"): one-shot sounds and
// looping ones, played with our own XAudio2 voices at the game's sound-effect volume (sndrep::SeGain). They are in
// the game's audio session, so the editor's mute (gamemute) silences them too. The loops pause while the game
// doesn't step (its pause menu, the window left) and resume with it.
// Files: 16-bit PCM WAV, mono or stereo, any rate (customstage: <stage folder>\<file>.wav).
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace stagesnd {

void SetLog(void (*log)(const char*));
// A one-shot sound (any thread). vol: x the game's effect volume (0..2); pan -1 left .. 1 right (mono files).
void Play(const std::wstring& path, float vol, float pan);
// Game thread, every stepped frame: the loops that should sound now (file -> volume); any other loop stops.
// Empty = silence (no custom stage).
void SetLoops(const std::vector<std::pair<std::wstring, float>>& loops);
// Drops cached files (the editor saved a sound).
void Invalidate();

}  // namespace stagesnd
