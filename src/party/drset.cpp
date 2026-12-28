#include "drset.h"
#include "drshared.h"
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
    auto rd = [](const wchar_t* k, int hi) { const int v = int(GetPrivateProfileIntW(L"stages", k, 0, Ini().c_str())); return v < 0 || v > hi ? 0 : v; };
    s.ledges = rd(L"ledges", 2); s.moving = rd(L"moving", 2); s.sounds = rd(L"sounds", 2); s.events = rd(L"events", 2); s.voids = rd(L"voids", 2);
    s.size = rd(L"size", 2); s.order = rd(L"order", 1);
    return s;
}

bool TraitsPass(const Settings& s, int t) {
    auto ok = [&](int want, int bit) { return want == 0 || (want == 1) == ((t & bit) != 0); };
    return ok(s.ledges, kHasLedges) && ok(s.moving, kIsMoving) && ok(s.sounds, kHasSounds) && ok(s.events, kHasEvents) && ok(s.voids, kHasVoid) &&
           (s.size == 0 || (s.size == 2) == ((t & kIsSmall) != 0));
}

std::vector<Preset> Presets() {
    const std::wstring path = g_dir + L"\\party_stages\\dangerroom_presets.json";
    std::string text;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") == 0 && f) {
        char buf[16384];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && text.size() < 4u * 1024 * 1024) text.append(buf, n);
        fclose(f);
    } else {
        text = StarterPresets();
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND &&
            _wfopen_s(&f, path.c_str(), L"wbx") == 0 && f) {   // (x: never over a file that is there)
            fwrite(text.data(), 1, text.size(), f);
            fclose(f);
        }
    }
    std::vector<Preset> v;
    J j;
    if (!Parse(text, &j)) return v;
    const J* l = j.Get("presets");
    if (!l || l->t != J::Arr) return v;
    auto strs = [](const J& o, const char* k) {
        std::vector<std::string> r;
        if (const J* a = o.Get(k); a && a->t == J::Arr) for (const J& e : a->a) if (e.t == J::Str && !e.s.empty()) r.push_back(e.s);
        return r;
    };
    static const J kNone;
    for (const J& e : l->a) {
        if (e.t != J::Obj || v.size() >= kMaxPresets) continue;
        Preset p;
        p.name = e.Text("name");
        if (p.name.find_first_not_of(' ') == std::string::npos) continue;
        const J& s = e.Get("stages") ? *e.Get("stages") : kNone;
        const J& m = e.Get("music") ? *e.Get("music") : kNone;
        Settings& q = p.s;
        q.useList = s.Text("mode") == "list";
        q.list = strs(s, "list");
        q.offTabs = strs(s, "offTabs"); q.offStages = strs(s, "off");
        q.floor = s.Int("floor", 0, 0, 2); q.favOnly = s.Flag("favOnly", false);
        q.ledges = s.Int("ledges", 0, 0, 2); q.moving = s.Int("moving", 0, 0, 2); q.sounds = s.Int("sounds", 0, 0, 2);
        q.events = s.Int("events", 0, 0, 2); q.voids = s.Int("voids", 0, 0, 2); q.size = s.Int("size", 0, 0, 2); q.order = s.Int("order", 0, 0, 1);
        q.secs = s.Int("secs", 0, 0, 600);
        if (q.secs > 1 && q.secs < 5) q.secs = 5;
        q.platforms = s.Int("platforms", 0, 0, 2); q.startFloor = s.Int("startFloor", 0, 0, 1);
        q.offGames = strs(m, "offGames"); q.offSongs = strs(m, "off");
        q.musicSwitch = m.Int("switch", 0, 0, 1); q.musicFavOnly = m.Flag("favOnly", false);
        v.push_back(std::move(p));
    }
    return v;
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
    const struct { const wchar_t* k; int v; } more[] = {{L"ledges", s.ledges}, {L"moving", s.moving}, {L"sounds", s.sounds},
                                                       {L"events", s.events}, {L"voids", s.voids}, {L"size", s.size}, {L"order", s.order}};
    for (const auto& e : more) WritePrivateProfileStringW(L"stages", e.k, std::to_wstring(e.v).c_str(), ini.c_str());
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
