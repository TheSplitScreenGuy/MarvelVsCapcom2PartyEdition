// Danger Room settings (TheSplitScreenGuy 2026-12-17): which stages the Danger Room rotates through and which songs it plays,
// set on the Danger Room screens after the stage selector (vsel / stageui) or in the editor (Danger Room page), and
// kept in <game>\party_stages\dangerroom.ini so every Danger Room session starts the same way. Lists hold what is
// switched OFF, so new stages / songs are on by default.
//   [stages] offTabs=X-MEN|MSH   off=<stage id>|...   floor=0 any / 1 only with floor breaks / 2 none
//            favOnly=0|1         secs=0 the stage's own / 1 random 10-30 s / else seconds per stage
//            platforms=0 on / 1 off / 2 random per stage (Hero Clash)
//            startFloor=0 floor 1 / 1 a random floor of a floor-break stage (TheSplitScreenGuy 2026-12-21)
//   [music]  offGames=MSH|...    (music::TabName)    off=<music::Track::file>|...
//            switch=0 a new song when the song ends / 1 when the stage changes (TheSplitScreenGuy 2026-12-19)
//            favOnly=0|1 only the favourite songs (party_music\favorites.ini; TheSplitScreenGuy 2026-12-18)
#pragma once
#include <string>
#include <vector>

namespace drset {

struct Settings {
    std::vector<std::string> offTabs, offStages, offGames, offSongs;
    int floor = 0;
    bool favOnly = false;
    int secs = 0;
    int musicSwitch = 0;   // 0 = when the song ends, 1 = when the stage changes
    bool musicFavOnly = false;   // [music] favOnly: only starred songs (music.h favourites)
    int startFloor = 0;    // [stages] startFloor: 0 floor 1, 1 random
    int platforms = 0;     // [stages] platforms: 0 on, 1 off, 2 random per stage (Hero Clash; TheSplitScreenGuy 2026-12-19)
};
constexpr int kSecsChoices[] = {0, 1, 15, 25, 40, 60};
constexpr int kSecsN = int(sizeof(kSecsChoices) / sizeof(kSecsChoices[0]));

void SetDir(const std::wstring& gameDir);
Settings Load();
bool Exists();   // dangerroom.ini is there (saved once)
void Save(const Settings& s);
bool Has(const std::vector<std::string>& v, const std::string& s);
void Set(std::vector<std::string>& v, const std::string& s, bool present);

}  // namespace drset
