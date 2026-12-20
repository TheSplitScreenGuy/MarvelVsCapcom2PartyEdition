// Test key presses without the game window in front (TheSplitScreenGuy 2026-12-06: the test scripts' keyboard presses and screen
// copies pulled the game to the front, "sometimes i need to message u but it takes focus back to the game").
// A script ("Enter,wait5000,Down,Right+Enter", the same syntax as src\tools\gamectl.ps1 keys) runs on its own thread;
// the keys it holds are added to the collection's menu input (sAppPad slot 0, through the game's own key -> pad bit
// table, right after the game's per-frame pad update) and to the mod's own menus (Held). Nothing goes through
// Windows' keyboard, so whatever window has focus is left alone.
#pragma once
#include <string>

namespace testkeys {
void SetLog(void (*log)(const char*));
bool Install();                       // hooks sAppPad::update (call until true; once the exe is unpacked)
bool Start(const std::string& script, int holdMs, int gapMs, std::string* err);   // false: busy / bad key
bool Busy();
bool Held(int vk);                    // a key the running script holds now (or a Tap)
// The mod's own key tap (not a test): vk reads as held for ms, through the same paths (players 3-6: F2 = pause).
void Tap(int vk, int ms);
void SetFocus(bool on);               // tests: the game believes its window is in front (menus run, keyboard read)
}
