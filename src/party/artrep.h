// Per-skin character art replacements: VERSUS hexagon, winner portrait, life-bar icon.
//
// The game fills every texture from game data through FUN_14004D290(app, id, w, h, fmt, src) (party.cpp
// replaces it with an identical copy that asks Replace first). Art textures:
//   VERSUS hexagon  tex 0x812..0x817  128x128 fmt 0x301 (VQ RGB565)   = screen file 0x03+c section 2
//   winner portrait tex 0x81D..0x81F  256x256 fmt 0x102 (twid. 4444) = winner file 0x99+c
//   life-bar icon   32x32 fmt 0x101 (twiddled RGB565)                = screen file 0x03+c section 0, icon #1
//   select portrait 64x256 column (pick + 1) of the side banner tex 0x810 / 0x811 (256x256 twiddled RGB565,
//                   filled from its staging only), kind "card"
// The fighter is found by comparing the source with the original art of the six characters in the
// current state block; its skin (skins assignment) names <paletteDir>\<CH>\art\<skin file>\<kind>.bin
// ("PART", u16 w, u16 h, RGBA8 rows top-down, written by the editor). If it exists, the texture is filled
// from it instead (twiddled 16-bit in the art's own colour format, which the converter takes for the same
// GPU texture).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace artrep {

void SetDir(const std::wstring& paletteDir);
void SetLog(void (*log)(const char*));
// The editor saved / deleted art: drop cached images (any thread).
void Invalidate();
// Game thread, from the texture fill. true = use *data / *fmt instead of the game's source.
bool Replace(uint32_t id, uint32_t w, uint32_t h, uint32_t fmt, const uint8_t* src, std::vector<uint8_t>* data, uint32_t* outFmt);
// Kind names used in files and the editor API.
bool KindOk(const std::string& kind, int* w, int* h);
// Select screen: which picks currently show a skin's portrait strip (changes when a skin is highlighted /
// chosen or the art is edited). The caller re-uploads the side banners (tex 0x810 / 0x811 from their
// staging) when it changes, so Replace patches them in.
std::string BannerSignature();
// Winner portrait of record `rec` in the current state block (its skin's uploaded winner art, else the
// game's): 256x256 RGBA (byte order R,G,B,A), rows bottom-up like the engine's textures. False if the
// record has no character or the art can't be read.
bool WinnerRgba(int rec, std::vector<uint32_t>* out);
// The same for character ch wearing custom skin `skin` ("" = built-in colours): the skin's winner art, else
// the game's (presets panel).
bool WinnerRgbaFor(int ch, const std::string& skin, std::vector<uint32_t>* out);
// Abyss forms (0x18..0x1A) have no select portrait strip: writes one made from their VERSUS art into the side
// banner's staging (column pick + 1). The caller marks the banner for upload.
bool BossStrip(int side, int pick, int ch);
// party.cpp, every step: true only in a Party Edition launch where a player picked an Abyss form. Gates the
// Abyss art in the game's own texture fills (winner screen, select banners), so the arcade boss stays vanilla.
void SetBossArt(bool on);
// Round robin (2026-12-29): the winner screen shows these portraits (rows bottom-up, by place in the team) whoever won the match
// the game ended through; nullptr = off.
void SetWinnerArt(const std::vector<uint32_t>* art3);
// The Abyss forms' VERSUS art (screen file 0x1B section 2, shared by 0x18..0x1A): 128x128 RGBA, rows bottom-up.
bool BossFaceRgba(int ch, std::vector<uint32_t>* out);
// Abyss 2 / 3 select-tile face (64x64 RGBA, rows top-down) cropped from the winner art; false = none (Abyss 1).
bool BossTileFace(int ch, std::vector<uint32_t>* out);
// The select banner's name strip for an Abyss form: the game's "ABYSS" lettering plus the form number. Writes the
// side's staging only where it differs; true = changed (the caller marks the banner dirty).
bool BossName(int side, int ch);

}  // namespace artrep
