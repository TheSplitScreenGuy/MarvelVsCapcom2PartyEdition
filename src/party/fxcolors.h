// Effect colours (TheSplitScreenGuy 2026-12-07: "reserve the glowing for true special effects like lightning, beams, fireballs,
// some melee effects" - helpers a character summons, like Rush or the Servbots, should be shaded like the fighter).
//
// Per character, one 16-bit mask per palette of its 8: bit c set = colour c of that palette is an EFFECT colour
// (no fighter shading, lights the stage / fighters as a special-move light). Clear bits are drawn as the fighter
// (rim light, normal maps, tint) wherever they appear. Colour 0 is transparent (bit 0 is never set).
//   - defaults: fxdefaults.h (mapped with the editor from which colours each character's frames use)
//   - the player's: <game>\party_fxcolors.json {"version":1,"user":{"1C":[m0..m7], ...}} (the editor's Sprite editor,
//     "Effect colours"), replacing a character's defaults
//   - a custom skin's own "fx": [m0..m7] (skins.h) beats both for fighters wearing it
// Palettes outside a fighter's 8 (shared system effect palettes) are always effects.
#pragma once
#include <cstdint>
#include <string>

namespace fxcolors {

void SetFile(const std::wstring& path);
void SetLog(void (*log)(const char*));
// The masks of character ch (0..0x3A): the player's map, else the default. False = no map at all (the old rule:
// palette 0 = body, other palettes only inside the body). Any thread.
bool Masks(int ch, uint16_t out[8]);
// Intro / win pose only: the colours still allowed to glow (ANDed with the masks). False = no pose rule.
// For helpers that appear only in those poses and share colours with real effects (Sakura's friend).
bool PoseMasks(int ch, uint16_t out[8]);
// Bumps whenever the player's map changes.
int Generation();
// {"defaults":{"1C":[..8..],...},"user":{...}}. Any thread.
std::string ReadJson();
// body = {"user":{"1C":[..8..],...}} (the whole user map; characters not listed go back to their defaults).
bool WriteJson(const std::string& body, std::string* err);

}  // namespace fxcolors
