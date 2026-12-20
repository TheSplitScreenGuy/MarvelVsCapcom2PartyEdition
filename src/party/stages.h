// MvC2 versus stages (stage id = state block S+0x6D04, read by the match loader FUN_14060C370(1) through the
// stage file tables 0x140A6AA80 / 0x140A6AA30). 17 ids 0x00..0x10: 0..7 the eight main stages, 9 / 0xA /
// 0xC..0x10 their second versions (arcade table 0x140A99000 maps 0,1,3..7 -> 9,A,C..10), 8 the final boss
// stage, 0xB the Training stage. Order + names for the party stage selector (stageui / vsel).
#pragma once

namespace stages {

constexpr int kCount = 17;
constexpr int kTraining = 0x0B;

struct Info { int id; const char* name; };
// Selector order (after RANDOM): each stage next to its other version, the boss stage, Training last.
constexpr Info kList[kCount] = {
    {0x00, "AIRSHIP"}, {0x09, "AIRSHIP (NIGHT)"},
    {0x01, "DESERT (SUNSET)"}, {0x0A, "DESERT (DAY)"},
    {0x02, "FACTORY"},
    {0x03, "CARNIVAL"}, {0x0C, "CARNIVAL (DUSK)"},
    {0x04, "SWAMP"}, {0x0D, "SWAMP (EVENING)"},
    {0x05, "CAVE"}, {0x0E, "CAVE (LAVA)"},
    {0x06, "CLOCK TOWER"}, {0x0F, "CLOCK TOWER (SNOW)"},
    {0x07, "GLACIER"}, {0x10, "RIVER RAFT"},
    {0x08, "FINAL STAGE"},
    {0x0B, "TRAINING"},
};

inline const char* Name(int id) {
    for (const Info& i : kList) if (i.id == id) return i.name;
    return "?";
}
// Selector index (0 = RANDOM, 1..kCount = kList) of a stage id; 0 if unknown.
inline int IndexOf(int id) {
    for (int i = 0; i < kCount; i++) if (kList[i].id == id) return i + 1;
    return 0;
}

}  // namespace stages
