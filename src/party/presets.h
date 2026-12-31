// Character presets (party select "LB: Presets" panel + the editor's Presets page).
//
// Stored in <game>\party_presets.json:
//   {"version":1,"presets":{"1":[P,...],"2":[P,...],"3":[P,...]}}      (key = team size = picks per team)
//   P = {"name":"RYU / KEN","picks":[{"char":<id 0..0x3A>,"skin":"<custom skin name or empty>",
//                                     "color":<built-in colour 0..5, used when skin is empty>,
//                                     "assist":<0 alpha, 1 beta, 2 gamma>}, ...]}   (exactly size picks)
// The editor reads / writes the whole file through editsrv (/api/presets); the DLL reads it (game thread,
// reloaded after any write) and appends to it when a team is saved at the select screen.
#pragma once
#include <string>
#include <vector>

namespace presets {

struct Pick {
    int ch = -1;
    std::string skin;   // custom skin name ("" = built-in colour)
    int color = 0;      // built-in colour set 0..5
    int assist = 0;     // 0..2
};
// Sizes 1..3 = one team's picks; 4..6 = a whole Hero Clash line-up (picks in seat order 1P, 2P, 3P ...,
// key "6" for the full six; TheSplitScreenGuy 2026-11-25).
constexpr int kMaxSize = 6;
// Boss Clash (TheSplitScreenGuy 2026-12-30) has lists of its own, next to the sizes 1..6: kBossList (key "boss": the boss's character,
// skin and settings) and kChalList + n (keys "c1".."c5": n challengers). A list id is a size 1..6 or one of these.
constexpr int kBossVals = 9;   // = selgame::kBossSetN
constexpr int kBossList = 7, kChalList = 7, kLists = 12;
inline int ListSize(int list) { return list <= kMaxSize ? list : list == kBossList ? 1 : list - kChalList; }
struct Preset {
    std::string name;
    int size = 1;
    int list = 0;                        // its list id (0 = its size)
    int boss[kBossVals] = {100, 150, 200, 0, 1, 0, 10, 10, 300};    // kBossList: selgame::BossSet
    Pick picks[kMaxSize];
};

void SetPath(const std::wstring& file);
void SetLog(void (*log)(const char*));
// Presets of a list (a size 1..kMaxSize, kBossList, kChalList + n), in the file's order. Game thread; reloads when the file changed.
const std::vector<Preset>& List(int list);
bool Same(const Preset& a, const Preset& b);   // the same picks (and boss settings), whatever the name
// Bumps on every reload (for draw caches).
int Generation();
// Appends a preset (its size list). Returns 1 = saved, 0 = an identical one exists, -1 = write failed.
int Add(const Preset& p);
// Whole file as JSON text (a default empty document if there is none). Any thread.
std::string ReadJson();
// Replaces the file (editor). Validates + normalises the JSON; false = rejected. Any thread.
bool WriteJson(const std::string& json, std::string* err);

}  // namespace presets
