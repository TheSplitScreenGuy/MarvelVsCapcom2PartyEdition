// Mute / unmute the whole game (all its audio sessions on every active output device), like the mute
// button in Windows' volume mixer. Used by the editor (working in the editor without the game's music).
#pragma once

namespace gamemute {

// Returns false if no audio session of this process was found.
bool Set(bool muted);
// The current state (read from the sessions; false if none found).
bool Get();

}  // namespace gamemute
