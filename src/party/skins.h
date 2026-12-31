// Custom palettes made with the palette editor (<game>\party_palettes\<CH>\<name>.json).
// Colour choice c on the select screen: 0..5 = built-in colour sets, 6.. = custom palette c - 6.
// In the match, a fighter with a custom palette gets the custom base set via +0x6C1 (loader), then this
// module overwrites its 8 palette source slots (state + 0x1040 + slot * 0x38) whenever they hold the
// base set's built-in colours, and marks them dirty so FUN_140613390 uploads them (effects keep working:
// flashes write other colours, which are left alone, and the restore is replaced again).
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "sprdata.h"

namespace skins {

constexpr int kMax = 100;         // custom palettes per character (the player's own; was 30, TheSplitScreenGuy 2026-12-16: "raise it to 100")
// Named palettes (2026-12-16): ready-made skins shipped with the mod in <game>\party_palettes\named\<CH>\*.json
// (src\tools\namedpalettes.py, installer "Named palettes"). Listed after the player's own, read-only in the editor.
constexpr int kMaxNamed = 40;
constexpr int kBuiltIn = 6;       // built-in colour sets come first in the colour choice

struct Palette {
    std::string name;
    int base = 0;                 // built-in set it was started from (used for the loader)
    uint16_t colors[8][16] = {};  // ARGB4444
    std::vector<sprdata::PieceEdit> edits;      // pixel edits (skins)
    std::vector<sprdata::FrameRedraw> redraws;  // redrawn frames (only the ones switched on)
    // Hyper background override ("hyperBg": "game" / "player" / "color" / "none", "hyperColor": "#RRGGBB"):
    // -1 = the Game settings choice, 0 game blue, 1 player colour, 2 hyperColor, 3 none (hyperbg.h).
    int hyperBg = -1;
    uint32_t hyperColor = 0x0000FF;
    // Effect colours of this skin ("fx": [8 numbers], fxcolors.h): bit c of fx[p] = colour c of palette p glows as
    // a special effect. Absent = the character's own map.
    bool hasFx = false;
    uint16_t fx[8] = {};
    bool generated = false;       // the "RANDOM COLOURS" entry (made here, no file)
    bool named = false;           // a named palette (party_palettes\named), not one of the player's
    // "steady": true (TheSplitScreenGuy 2026-12-16): the game's palette shimmer / white flashes (Iceman, Silver Samurai...) are
    // replaced by the skin's plain colours instead of being shown.
    bool steady = false;
    // "armorColor": "#RRGGBB" (TheSplitScreenGuy 2026-12-30): Boss Clash's super armor in this colour; absent = the usual blue.
    bool hasArmor = false;
    uint32_t armorColor = 0;
};

// Graphics / frame blocks of custom palette i of character ch (built once per change), or nullptr when
// it has no pixel edits or redraws. Game thread.
const sprdata::SkinData* Skin(int ch, int i);

// Colour grid columns on the select screen for `total` choices (3 x 2 with only the built-in sets).
inline int GridCols(int total) { return total <= kBuiltIn ? 3 : 6; }

void SetDir(const std::wstring& dir);
// Called (from any thread) after the editor saved or deleted a palette of character ch.
void Invalidate(int ch);
// Number of custom palettes of character ch (loads/reloads them when needed; game thread).
int Count(int ch);
// Custom palette i of character ch, or nullptr.
const Palette* Get(int ch, int i);
// Bumps whenever any character's palettes change (for preview caches).
int Generation();

// Choice c (0..5 built-in, 6.. custom) -> built-in set for the loader.
int BaseSet(int ch, int c);

// Fighter record i (0..5, = side + pick * 2) uses choice c of character ch in the coming match.
void Assign(int rec, int ch, int c);
void ClearAssignments();
// Simultaneous select: assignments per match (0..2).
void SetInstance(int k);
// Name of the custom skin fighter record rec wears when it is character ch ("" = built-in colours).
std::string AssignedSkinName(int rec, int ch);
// The hyper background override of the skin fighter record rec wears as character ch (Palette::hyperBg /
// hyperColor). False when it has none (built-in colours, or "use the setting").
bool HyperOverride(int rec, int ch, int* mode, uint32_t* rgb);
// The super armor colour of the skin fighter record rec wears as character ch (Palette::armorColor). False when it has none.
bool ArmorColor(int rec, int ch, uint32_t* rgb);
// The effect-colour masks of the skin fighter record rec wears as character ch (Palette::fx). False when it has
// none (built-in colours, or a skin without its own map).
bool FxOverride(int rec, int ch, uint16_t out[8]);
// Game thread, every frame: keeps assigned custom palettes in the fighters' palette slots and, in a
// match, skins' graphics / frames in place (re-building the pre-cached frames when they change).
void Apply(bool inMatch);
void GameRestarted();   // MvC2 started again: no graphics swaps until the old match has ended
// Game thread, right before MvC2 uploads its palettes: the live match's (0..2) skins' colours only.
void BeforeUpload(int live);
void SetLog(void (*log)(const char*));

// Random palette (TheSplitScreenGuy 2026-12-09): every character's skin list starts (right after the built-in sets; it ended the list until 2026-12-16) with a generated "RANDOM COLOURS" skin (party.ini
// [select] randomPalette=1). Its main colours (not the effect colours) get new random hues; Reroll makes new ones
// (the select calls it when the cursor lands on that row). Game thread.
void SetRandomPalette(bool on);
bool RandomPaletteSetting();
void Reroll(int ch);
bool IsGenerated(int ch, int c);   // c = colour choice (6.. = custom)

}  // namespace skins
