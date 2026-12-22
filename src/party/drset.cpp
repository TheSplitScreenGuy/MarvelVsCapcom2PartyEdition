#include "drset.h"
#define NOMINMAX
#include <windows.h>
#include <algorithm>

namespace drset {
namespace {
std::wstring g_dir;
std::wstring Ini() { return g_dir + L"\\party_stages\\dangerroom.ini"; }
std::wstring W(const std::string& s) { return std::wstring(s.begin(), s.end()); }
std::string Get(const wchar_t* sec, const wchar_t* key) {
    std::vector<wchar_t> b(65536);
    GetPrivateProfileStringW(sec, key, L"", b.data(), DWORD(b.size()), Ini().c_str());
    std::string s;
    for (const wchar_t* p = b.data(); *p; p++) s += char(*p < 128 ? *p : '?');
    return s;
}
std::vector<std::string> Split(const std::string& s) {
    std::vector<std::string> v;
    size_t a = 0;
    while (a <= s.size()) {
        size_t b = s.find('|', a);
        if (b == std::string::npos) b = s.size();
        if (b > a) v.push_back(s.substr(a, b - a));
        a = b + 1;
    }
    return v;
}
std::string Join(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& x : v) { if (!s.empty()) s += '|'; s += x; }
    return s;
}
}  // namespace

void SetDir(const std::wstring& gameDir) { g_dir = gameDir; }
bool Exists() { return GetFileAttributesW(Ini().c_str()) != INVALID_FILE_ATTRIBUTES; }

Settings Load() {
    Settings s;
    s.offTabs = Split(Get(L"stages", L"offTabs"));
    s.offStages = Split(Get(L"stages", L"off"));
    s.offGames = Split(Get(L"music", L"offGames"));
    s.offSongs = Split(Get(L"music", L"off"));
    s.floor = int(GetPrivateProfileIntW(L"stages", L"floor", 0, Ini().c_str()));
    if (s.floor < 0 || s.floor > 2) s.floor = 0;
    s.favOnly = GetPrivateProfileIntW(L"stages", L"favOnly", 0, Ini().c_str()) != 0;
    s.secs = int(GetPrivateProfileIntW(L"stages", L"secs", 0, Ini().c_str()));
    if (s.secs < 0 || s.secs > 600) s.secs = 0;
    s.platforms = int(GetPrivateProfileIntW(L"stages", L"platforms", 0, Ini().c_str()));
    if (s.platforms < 0 || s.platforms > 2) s.platforms = 0;
    s.startFloor = GetPrivateProfileIntW(L"stages", L"startFloor", 0, Ini().c_str()) == 1 ? 1 : 0;
    s.musicSwitch = GetPrivateProfileIntW(L"music", L"switch", 0, Ini().c_str()) == 1 ? 1 : 0;
    s.musicFavOnly = GetPrivateProfileIntW(L"music", L"favOnly", 0, Ini().c_str()) != 0;
    return s;
}

void Save(const Settings& s) {
    CreateDirectoryW((g_dir + L"\\party_stages").c_str(), nullptr);
    const std::wstring ini = Ini();
    WritePrivateProfileStringW(L"stages", L"offTabs", W(Join(s.offTabs)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"stages", L"off", W(Join(s.offStages)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"stages", L"floor", std::to_wstring(s.floor).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"stages", L"favOnly", s.favOnly ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"stages", L"secs", std::to_wstring(s.secs).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"stages", L"platforms", std::to_wstring(s.platforms).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"stages", L"startFloor", s.startFloor ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"music", L"offGames", W(Join(s.offGames)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"music", L"off", W(Join(s.offSongs)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"music", L"switch", s.musicSwitch ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"music", L"favOnly", s.musicFavOnly ? L"1" : L"0", ini.c_str());
}

bool Has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }
void Set(std::vector<std::string>& v, const std::string& s, bool present) {
    auto it = std::find(v.begin(), v.end(), s);
    if (present && it == v.end()) v.push_back(s);
    if (!present && it != v.end()) v.erase(it);
}

}  // namespace drset
