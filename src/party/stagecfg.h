// Per-stage overrides of the graphics settings (2026-11-25, TheSplitScreenGuy: "per stage overrides ... with also a global
// settings section"). Each stage may override any of these; an unset one (-1) uses the global setting (atmos /
// shaderfx). Stored in party.ini sections [stage00] .. [stage10]; the editor's Game settings page edits them
// (/api/stagecfg).
//
//   fx            stage atmosphere on / off (0 / 1)          global: atmos::Fx()
//   fxStrength    atmosphere strength %, 0..200              global: atmos::FxStrength()
//   light         stage light on fighters (0 / 1)            global: atmos::Light()
//   lightStrength light strength %, 0..200                   global: atmos::LightStrength()
//   fighterLight  0 rim glow, 1 normal maps, 2 both          global: shaderfx::LightMode()
//   rimStyle      0 classic, 1 bold                          global: shaderfx::RimStyle()
//   normalSmooth  normal-map smoothing %, 0..100             global: shaderfx::NormalSmooth()
//   shade         fighters darker by %, 0..60                default per stage (cave 26, else 0)
//   reflect       water reflections on the fighters %, 0..200  default per stage (cave 100, else 0)
//   auroraSize    Hero Clash: how much the aurora grows as the view widens %, 0..200 (0 = the original size)
//                 default per stage (glacier 100; only the glacier has one - atmos BigSky, the C19 rule)
#pragma once
#include <string>

namespace stagecfg {

constexpr int kStages = 17;   // stage ids 0x00..0x10
enum Key { kFx, kFxStrength, kLight, kLightStrength, kFighterLight, kRimStyle, kNormalSmooth, kShade, kReflect, kAuroraSize, kKeys };

void SetLog(void (*log)(const char*));
void Load(const std::wstring& ini);   // read every [stageXX] section (start)
// Set one override (value -1 = back to global / default); clamped, written to party.ini. False: bad key / stage.
bool Set(int stage, const char* key, int value);
// Editor: {"stages":{"05":{"shade":30},...},"defaults":{"05":{"shade":26,"reflect":100},...},"keys":[...]}
std::string Json();

int Override(int stage, Key k);   // -1 = none
// Custom stages (2026-12-05): while one stands in for `stage` (its base), vals[key] (-1 = the global setting)
// replace that stage's own [stageXX] overrides and defaults. stage -1 = none.
void SetCustom(int stage, const int vals[kKeys]);
// Effective values for a stage (stage < 0 or unknown: the global ones).
bool Fx(int stage);
int FxStrength(int stage);
bool Light(int stage);
int LightStrength(int stage);
int FighterLight(int stage);
int RimStyle(int stage);
int NormalSmooth(int stage);
int Shade(int stage);
int Reflect(int stage);
int AuroraSize(int stage);

}  // namespace stagecfg
