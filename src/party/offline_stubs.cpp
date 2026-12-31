// party_editor.exe (offline editor, 2026-12-06): stand-ins for the game-side modules the editor server (editsrv.cpp)
// calls. The settings hold party.ini's values (same keys and defaults as party.cpp's start-up), the game files come
// from <game>\party_cache\editor (written by the DLL while the game runs: editsrv WriteCache), and the "apply at once"
// hooks do nothing (the game reads the files / party.ini at its next start).
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>
#include "offline.h"
#include "sprdata.h"
#include "music.h"
#include "selfx.h"
#include "customstage.h"
#include "input.h"

namespace offline {
std::wstring g_game, g_cache;
int Ini(const wchar_t* sec, const wchar_t* key, int def) {
    return int(GetPrivateProfileIntW(sec, key, def, (g_game + L"\\party.ini").c_str()));
}
bool ReadAll(const std::wstring& p, std::string* out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"rb") || !f) return false;
    out->clear();
    char b[65536];
    size_t n;
    while ((n = fread(b, 1, sizeof(b), f)) > 0) out->append(b, n);
    fclose(f);
    return true;
}
}  // namespace offline
using offline::Ini;

namespace {
int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
// settings (party.cpp's start-up keys / defaults); the setters keep the value for the next GET
int s_fx = -1, s_light, s_fxStr, s_lightStr, s_moveLight, s_moveShadows, s_fill, s_space, s_shaders, s_lightMode,
    s_smooth, s_rim, s_hyper, s_hyperClash, s_hyperParts, s_hyperPartsClash, s_hyperTeam, s_hyperPartsTeam, s_hyperSolo, s_facing, s_shadows, s_follow, s_collapse, s_collapseDelay, s_collapseAnim, s_rndPal, s_teamArrows, s_armorFx, s_songBanner, s_sphereFx;
void Load() {
    if (s_fx != -1) return;
    s_fx = Ini(L"gfx", L"stageFx", 1) != 0;
    s_light = Ini(L"gfx", L"stageLight", 1) != 0;
    s_fxStr = Clamp(Ini(L"gfx", L"stageFxStrength", 100), 0, 200);
    s_lightStr = Clamp(Ini(L"gfx", L"stageLightStrength", 100), 0, 200);
    s_moveLight = Clamp(Ini(L"gfx", L"moveLight", 100), 0, 200);
    s_moveShadows = Clamp(Ini(L"gfx", L"moveShadows", 100), 0, 200);
    s_fill = Ini(L"gfx", L"stageFill", 1) != 0;
    s_space = Ini(L"gfx", L"stageFxSpace", 0) != 0;
    s_shaders = Ini(L"gfx", L"shaders", 1) != 0;
    s_lightMode = Clamp(Ini(L"gfx", L"fighterLight", 2), 0, 2);
    s_smooth = Clamp(Ini(L"gfx", L"normalSmooth", 80), 0, 100);
    s_rim = Ini(L"gfx", L"rimStyle", 1) ? 1 : 0;
    s_hyper = Clamp(Ini(L"gfx", L"hyperBg", 1), 0, 2);
    s_hyperClash = Clamp(Ini(L"gfx", L"hyperBgClash", 2), 0, 2);   // (default No effect, TheSplitScreenGuy 2026-12-17)
    s_hyperParts = Clamp(Ini(L"gfx", L"hyperParts", 15), 0, 15);
    s_hyperPartsClash = Clamp(Ini(L"gfx", L"hyperPartsClash", 15), 0, 15);
    s_hyperSolo = Clamp(Ini(L"gfx", L"hyperBgSolo", 0), 0, 2);
    s_hyperTeam = Clamp(Ini(L"gfx", L"hyperBgTeam", 2), 0, 2);
    s_hyperPartsTeam = Clamp(Ini(L"gfx", L"hyperPartsTeam", 15), 0, 15);
    s_facing = Clamp(Ini(L"clash", L"facing", 2), 0, 2);
    s_shadows = Clamp(Ini(L"gfx", L"shadows", 2), 0, 2);
    s_follow = Clamp(Ini(L"gfx", L"shadowFollow", 1), 0, 2);
    s_collapse = Ini(L"simul", L"collapse", 1) != 0;
    s_collapseDelay = Clamp(Ini(L"simul", L"collapseDelay", 10), 0, 10);
    s_collapseAnim = Ini(L"simul", L"collapseAnim", 1) != 0;
    s_rndPal = Ini(L"select", L"randomPalette", 1) != 0;
    s_teamArrows = Ini(L"clash", L"teamArrows", 1) != 0;
    s_armorFx = Ini(L"clash", L"bossArmorFx", 1) != 0;
    s_songBanner = Ini(L"music", L"songBanner", 1) != 0;
    s_sphereFx = Ini(L"select", L"sphereFx", 1) != 0;
}
#define GETSET(ns, Get, Set, T, var, lo, hi) \
    namespace ns { T Get() { Load(); return T(var); } void Set(T v) { Load(); var = Clamp(int(v), lo, hi); } }
}  // namespace

GETSET(atmos, Fx, SetFx, bool, s_fx, 0, 1)
GETSET(atmos, Light, SetLight, bool, s_light, 0, 1)
GETSET(atmos, FxStrength, SetFxStrength, int, s_fxStr, 0, 200)
GETSET(atmos, LightStrength, SetLightStrength, int, s_lightStr, 0, 200)
GETSET(atmos, MoveLight, SetMoveLight, int, s_moveLight, 0, 200)
GETSET(atmos, StageFill, SetStageFill, bool, s_fill, 0, 1)
GETSET(atmos, ScreenSpace, SetScreenSpace, bool, s_space, 0, 1)
GETSET(shadow, MoveShadows, SetMoveShadows, int, s_moveShadows, 0, 200)
GETSET(shadow, Style, SetStyle, int, s_shadows, 0, 2)
GETSET(shadow, Follow, SetFollow, int, s_follow, 0, 2)
GETSET(shaderfx, Enabled, SetEnabled, bool, s_shaders, 0, 1)
GETSET(shaderfx, LightMode, SetLightMode, int, s_lightMode, 0, 2)
GETSET(shaderfx, NormalSmooth, SetNormalSmooth, int, s_smooth, 0, 100)
GETSET(shaderfx, RimStyle, SetRimStyle, int, s_rim, 0, 1)
GETSET(hyperbg, ModeSetting, SetMode, int, s_hyper, 0, 2)
GETSET(hyperbg, ClashModeSetting, SetClashMode, int, s_hyperClash, 0, 2)
GETSET(hyperbg, PartsSetting, SetParts, int, s_hyperParts, 0, 15)
GETSET(hyperbg, ClashPartsSetting, SetClashParts, int, s_hyperPartsClash, 0, 15)
GETSET(hyperbg, SoloModeSetting, SetSoloMode, int, s_hyperSolo, 0, 2)
GETSET(hyperbg, TeamModeSetting, SetTeamMode, int, s_hyperTeam, 0, 2)
GETSET(hyperbg, TeamPartsSetting, SetTeamParts, int, s_hyperPartsTeam, 0, 15)
GETSET(selgame, ClashFacing, SetClashFacing, int, s_facing, 0, 2)
GETSET(simul, Collapse, SetCollapse, bool, s_collapse, 0, 1)
GETSET(simul, CollapseDelay, SetCollapseDelay, int, s_collapseDelay, 0, 10)
GETSET(simul, CollapseAnim, SetCollapseAnim, bool, s_collapseAnim, 0, 1)
GETSET(skins, RandomPaletteSetting, SetRandomPalette, bool, s_rndPal, 0, 1)
GETSET(selgame, TeamArrows, SetTeamArrows, bool, s_teamArrows, 0, 1)
GETSET(selgame, ArmorFx, SetArmorFx, bool, s_armorFx, 0, 1)
GETSET(music, SongBanner, SetSongBanner, bool, s_songBanner, 0, 1)
GETSET(selfx, Enabled, SetEnabled, bool, s_sphereFx, 0, 1)
namespace selgame {   // Team Play colours: [clash] team1Color / team2Color (rrggbb; unset = 1P / 2P's player colour)
int s_teamCol[2] = {-2, -2};
int TeamColorSetting(int team) {
    if (team != 0 && team != 1) return -1;
    if (s_teamCol[team] == -2) {
        wchar_t v[16] = {};
        GetPrivateProfileStringW(L"clash", team ? L"team2Color" : L"team1Color", L"", v, 16, (offline::g_game + L"\\party.ini").c_str());
        wchar_t* e = nullptr;
        const long c = wcstol(v[0] == L'#' ? v + 1 : v, &e, 16);
        s_teamCol[team] = v[0] && e && !*e ? int(c & 0xFFFFFF) : -1;
    }
    return s_teamCol[team];
}
void SetTeamColor(int team, int rgb) { if (team == 0 || team == 1) s_teamCol[team] = rgb < 0 ? -1 : (rgb & 0xFFFFFF); }
uint32_t TeamColorArgb(int team) {   // (default: party.ini [colors] p1 / p2, else the built-in magenta / sky blue)
    const int c = TeamColorSetting(team & 1);
    if (c >= 0) return 0xFF000000u | uint32_t(c);
    wchar_t v[32] = {};
    GetPrivateProfileStringW(L"colors", (team & 1) ? L"p2" : L"p1", L"", v, 32, (offline::g_game + L"\\party.ini").c_str());
    int r, g, b;
    if (swscanf_s(v, L"%d,%d,%d", &r, &g, &b) == 3) return 0xFF000000u | (uint32_t(r & 255) << 16) | (uint32_t(g & 255) << 8) | uint32_t(b & 255);
    return (team & 1) ? 0xFF66CCFFu : 0xFFFF00FFu;
}
}  // namespace selgame
namespace input {   // the Controls page: party.ini [buttons] P1..P6 (no controllers here; the game reads them at its next start)
bool PlayerLayout(int seat, uint32_t row[12]) {
    wchar_t v[160];
    GetPrivateProfileStringW(L"buttons", (L"P" + std::to_wstring(seat + 1)).c_str(), L"", v, 160, (offline::g_game + L"\\party.ini").c_str());
    int n = 0;
    for (const wchar_t* q = v; *q && n < 12;) {
        row[n++] = uint32_t(wcstoul(q, nullptr, 10));
        q = wcschr(q, L',');
        if (!q) break;
        q++;
    }
    return n == 12;
}
bool SetPlayerLayout(int seat, const uint32_t* row) {
    std::wstring v;
    for (int k = 0; row && k < 12; k++) v += (k ? L"," : L"") + std::to_wstring(row[k]);
    return WritePrivateProfileStringW(L"buttons", (L"P" + std::to_wstring(seat + 1)).c_str(), row ? v.c_str() : nullptr, (offline::g_game + L"\\party.ini").c_str()) != FALSE;
}
std::string ControlsJson() {
    std::string s = "{\"live\":false,\"players\":[";
    for (int p = 0; p < 6; p++) {
        uint32_t row[12] = {1, 4, 2, 5, 6, 12, 3, 16, 0, 0, 0, 0};   // (the collection's default)
        const bool own = PlayerLayout(p, row);
        s += std::string(p ? "," : "") + "{\"on\":false,\"pad\":\"\",\"held\":0,\"from\":\"" + (own ? "player" : "game") + "\",\"tab\":0,\"row\":[";
        for (int k = 0; k < 12; k++) s += (k ? "," : "") + std::to_string(row[k]);
        s += "]}";
    }
    return s + "]}";
}
}  // namespace input
namespace shaderfx { void SetDebug(int) {} void RequestTrace() {} }   // a live view only

// live-only / cache invalidation: nothing to do offline
namespace skins { void Invalidate(int) {} }
namespace sndrep { void Invalidate() {} }
namespace artrep {
void Invalidate() {}
bool KindOk(const std::string& kind, int* w, int* h) {   // as artrep.cpp
    static const char* n[4] = {"versus", "winner", "icon", "card"};
    static const int kw[4] = {128, 256, 32, 64}, kh[4] = {128, 256, 32, 256};
    for (int k = 0; k < 4; k++)
        if (kind == n[k]) { if (w) *w = kw[k]; if (h) *h = kh[k]; return true; }
    return false;
}
}  // namespace artrep
namespace gamemute { bool Get() { return false; } bool Set(bool) { return false; } }
namespace music {
void RequestReload() {}
const char* VanillaDir() { return "nativeDX11x64\\sound\\bgm\\mvc2\\wav"; }
std::vector<Track> TracksCopy() {   // the vanilla list from the cache (music.txt: "file|name" lines)
    std::vector<Track> v;
    std::string d;
    if (!offline::ReadAll(offline::g_cache + L"\\music.txt", &d)) return v;
    size_t a = 0;
    while (a < d.size()) {
        size_t b = d.find('\n', a);
        std::string line = d.substr(a, b == std::string::npos ? std::string::npos : b - a);
        a = b == std::string::npos ? d.size() : b + 1;
        size_t p = line.find('|');
        if (p == std::string::npos) continue;
        Track t;
        t.file = line.substr(0, p);
        t.name = line.substr(p + 1);
        while (!t.name.empty() && (t.name.back() == '\r' || t.name.back() == '\n')) t.name.pop_back();
        v.push_back(t);
    }
    return v;
}
}  // namespace music

// game files from the cache
namespace sprdata {
bool FileBytes(int id, std::vector<uint8_t>* out) {
    out->clear();
    wchar_t n[32];
    swprintf_s(n, L"\\f_%03X.bin", id);
    std::string d;
    if (!offline::ReadAll(offline::g_cache + n, &d) || d.empty()) return false;
    out->assign(d.begin(), d.end());
    return true;
}
uint32_t FileSize(int id) {
    wchar_t n[32];
    swprintf_s(n, L"\\f_%03X.bin", id);
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW((offline::g_cache + n).c_str(), GetFileExInfoStandard, &fa)) return 0;
    return fa.nFileSizeLow;
}
bool TileTables(uint8_t out[2 * 8 * 512]) {
    std::string d;
    if (!offline::ReadAll(offline::g_cache + L"\\tiles.bin", &d) || d.size() != 2 * 8 * 512) return false;
    memcpy(out, d.data(), d.size());
    return true;
}
const char* CharName(int ch) {
    static const char* n[0x3B] = {
        "Ryu", "Zangief", "Guile", "Morrigan", "Anakaris", "Strider Hiryu", "Cyclops", "Wolverine", "Psylocke", "Iceman",
        "Rogue", "Captain America", "Spider-Man", "Hulk", "Venom", "Dr. Doom", "Tron Bonne", "Jill", "Hayato", "Ruby Heart",
        "SonSon", "Amingo", "Marrow", "Cable", "Abyss (1)", "Abyss (2)", "Abyss (3)", "Chun-Li", "Mega Man", "Roll",
        "Akuma", "B.B. Hood", "Felicia", "Charlie", "Sakura", "Dan", "Cammy", "Dhalsim", "M. Bison", "Ken",
        "Gambit", "Juggernaut", "Storm", "Sabretooth", "Magneto", "Shuma-Gorath", "War Machine", "Silver Samurai", "Omega Red", "Spiral",
        "Colossus", "Iron Man", "Sentinel", "Blackheart", "Thanos", "Jin", "Captain Commando", "Wolverine (Bone)", "Servbot"};
    return ch >= 0 && ch < 0x3B ? n[ch] : "?";
}
}  // namespace sprdata

// Custom stages: the file side of customstage::Api (customstage.cpp), without the renderer. The stage in use for
// matches is the game's choice (none offline); a stage.json POST must be a JSON object.
namespace customstage {
namespace {
std::wstring Root() { return offline::g_game + L"\\party_stages\\custom"; }
std::wstring Widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }
bool ValidId(const std::string& s) {
    if (s.empty() || s.size() > 40) return false;
    for (char c : s) if (!(isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) return false;
    return true;
}
bool ValidFile(const std::string& s) {
    if (s.size() < 5 || s.size() > 64 || s[0] == '.') return false;
    for (char c : s) if (!(isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.')) return false;
    std::string ext = s.substr(s.size() - 4);
    for (auto& c : ext) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return (ext == ".png" || ext == ".obj" || ext == ".wav") && s.find("..") == std::string::npos;   // pictures, 3D model layers, sounds
}
bool IsObj(const std::string& s) {
    return s.size() > 4 && _stricmp(s.c_str() + s.size() - 4, ".obj") == 0;
}
std::string JsonStr(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
        else o += c;
    }
    return o + "\"";
}
// "name" of a stage.json (top-level string; good enough for the list - the editor reads the whole file itself)
std::string NameOf(const std::string& j, const std::string& def) {
    size_t p = j.find("\"name\"");
    if (p == std::string::npos) return def;
    p = j.find(':', p);
    if (p == std::string::npos) return def;
    p = j.find('"', p);
    if (p == std::string::npos) return def;
    std::string o;
    for (size_t i = p + 1; i < j.size() && j[i] != '"'; i++) {
        if (j[i] == '\\' && i + 1 < j.size()) i++;
        o += j[i];
    }
    return o.empty() ? def : o;
}
bool LooksLikeObject(const std::string& b) {
    size_t a = b.find_first_not_of(" \t\r\n"), e = b.find_last_not_of(" \t\r\n");
    return a != std::string::npos && b[a] == '{' && b[e] == '}';
}
bool WriteAt(const std::wstring& path, const std::string& data, size_t offset) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), offset ? L"r+b" : L"wb") || !f) return false;
    bool ok = _fseeki64(f, int64_t(offset), SEEK_SET) == 0 && fwrite(data.data(), 1, data.size(), f) == data.size();
    fclose(f);
    return ok;
}
// whole files (stage.json, tabs.json): a temp file renamed over the old one (QoL review 2026-12-19)
bool WriteWhole(const std::wstring& path, const std::string& data) {
    const std::wstring tmp = path + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") || !f) return false;
    bool ok = data.empty() || fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fclose(f) == 0 && ok;
    if (ok) ok = MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!ok) DeleteFileW(tmp.c_str());
    return ok;
}
std::vector<std::string> Split(const std::string& rest) {
    std::vector<std::string> v;
    size_t a = 0;
    for (;;) { size_t b = rest.find('/', a); v.push_back(rest.substr(a, b == std::string::npos ? std::string::npos : b - a)); if (b == std::string::npos) break; a = b + 1; }
    return v;
}
void MakeDirs(const std::wstring& dir) {
    CreateDirectoryW((offline::g_game + L"\\party_stages").c_str(), nullptr);
    CreateDirectoryW(Root().c_str(), nullptr);
    CreateDirectoryW(dir.c_str(), nullptr);
}
}  // namespace

bool Api(bool get, bool post, const std::string& path, const std::string& body, int* status, std::string* out,
         const char** type) {
    *type = "text/plain";
    *status = 200;
    const std::wstring root = Root();
    // the MvC2 stages' "plays in" (as customstage.cpp: party_stages\plays.ini [plays] "0E"=1 regular / 2 Hero Clash)
    const std::wstring playsIni = root.substr(0, root.find_last_of(L'\\')) + L"\\plays.ini";
    if (path == "/api/cstage-tabs") {   // as customstage.cpp TabsApi: party_stages\tabs.json, the tab order (TheSplitScreenGuy 2026-12-17)
        const std::wstring tabsJson = root.substr(0, root.find_last_of(L'\\')) + L"\\tabs.json";
        if (get) {
            if (!offline::ReadAll(tabsJson, out)) *out = "{\"order\":[]}";
            *type = "application/json";
            return true;
        }
        if (!post || !LooksLikeObject(body)) { *status = 400; *out = "not valid json"; return true; }
        MakeDirs(root.substr(0, root.find_last_of(L'\\')));
        if (!WriteWhole(tabsJson, body)) { *status = 500; *out = "write failed"; return true; }
        *out = "ok";
        return true;
    }
    if (get && path == "/api/cstage-plays") {
        std::string j = "{";
        for (int id = 0; id < 0x20; id++) {
            wchar_t k[8]; swprintf_s(k, L"%02X", id);
            char ks[8]; sprintf_s(ks, "%02X", id);
            const int v = int(GetPrivateProfileIntW(L"plays", k, 0, playsIni.c_str()));
            j += std::string(id ? "," : "") + "\"" + ks + "\":" + std::to_string(v >= 0 && v <= 3 ? v : 0);
        }
        *out = j + "}";
        *type = "application/json";
        return true;
    }
    if (post && path.rfind("/api/cstage-plays/", 0) == 0) {
        auto parts = Split(path.substr(18));
        int id = -1, v = -1;
        if (parts.size() == 2 && parts[0].size() == 2 && parts[1].size() == 1) {
            id = int(strtol(parts[0].c_str(), nullptr, 16)); v = parts[1][0] - '0';
            if (!isxdigit(static_cast<unsigned char>(parts[0][0])) || !isxdigit(static_cast<unsigned char>(parts[0][1]))) id = -1;
        }
        if (id < 0 || id >= 0x20 || v < 0 || v > 3) {   // (3 = hidden)
        *status = 400; *out = "bad stage or value"; return true; }
        wchar_t k[8], val[4]; swprintf_s(k, L"%02X", id); swprintf_s(val, L"%d", v);
        MakeDirs(root.substr(0, root.find_last_of(L'\\')));
        if (!WritePrivateProfileStringW(L"plays", k, v ? val : nullptr, playsIni.c_str())) { *status = 500; *out = "can't write plays.ini"; return true; }
        *out = "ok";
        return true;
    }
    if (get && path == "/api/cstage") {
        std::string j = "{\"match\":\"\",\"stages\":[";
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((root + L"\\*").c_str(), &fd);
        bool first = true;
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
                std::wstring w = fd.cFileName;
                std::string id(w.begin(), w.end()), text;
                if (!ValidId(id)) continue;
                std::string name = offline::ReadAll(root + L"\\" + w + L"\\stage.json", &text) ? NameOf(text, id) : id;
                j += std::string(first ? "" : ",") + "{\"id\":" + JsonStr(id) + ",\"name\":" + JsonStr(name) + "}";
                first = false;
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        *out = j + "]}";
        *type = "application/json";
        return true;
    }
    if (path.rfind("/api/cstage/", 0) == 0) {
        auto parts = Split(path.substr(12));
        if (parts.empty() || !ValidId(parts[0]) || parts.size() > 2) { *status = 400; *out = "bad id"; return true; }
        const std::wstring dir = root + L"\\" + Widen(parts[0]);
        if (get && parts.size() == 1) {
            if (!offline::ReadAll(dir + L"\\stage.json", out)) { *status = 404; *out = "no stage"; return true; }
            *type = "application/json";
            return true;
        }
        if (get && parts.size() == 2) {
            if (!ValidFile(parts[1]) || !offline::ReadAll(dir + L"\\" + Widen(parts[1]), out)) { *status = 404; *out = "no file"; return true; }
            *type = IsObj(parts[1]) ? "text/plain" : _stricmp(parts[1].c_str() + parts[1].size() - 4, ".wav") == 0 ? "audio/wav" : "image/png";
            return true;
        }
        if (post && parts.size() == 1) {
            if (!LooksLikeObject(body)) { *status = 400; *out = "not valid json"; return true; }
            MakeDirs(dir);
            if (!WriteWhole(dir + L"\\stage.json", body)) { *status = 500; *out = "write failed"; return true; }
            *out = "ok";
            return true;
        }
        *status = 405; *out = "method";
        return true;
    }
    if (post && path.rfind("/api/cstage-up/", 0) == 0) {
        auto parts = Split(path.substr(15));
        if (parts.size() != 3 || !ValidId(parts[0]) || !ValidFile(parts[1])) { *status = 400; *out = "bad path"; return true; }
        const std::wstring dir = root + L"\\" + Widen(parts[0]);
        MakeDirs(dir);
        size_t offset = size_t(_strtoui64(parts[2].c_str(), nullptr, 10));
        if (offset > 64u * 1024 * 1024 || !WriteAt(dir + L"\\" + Widen(parts[1]), body, offset)) { *status = 500; *out = "write failed"; return true; }
        *out = "ok";
        return true;
    }
    if (post && path.rfind("/api/cstage-delfile/", 0) == 0) {
        auto parts = Split(path.substr(20));
        if (parts.size() != 2 || !ValidId(parts[0]) || !ValidFile(parts[1])) { *status = 400; *out = "bad path"; return true; }
        DeleteFileW((root + L"\\" + Widen(parts[0]) + L"\\" + Widen(parts[1])).c_str());
        *out = "ok";
        return true;
    }
    if (post && path.rfind("/api/cstage-dup/", 0) == 0) {   // as customstage.cpp: copy a stage under a new id
        auto parts = Split(path.substr(16));
        if (parts.size() != 2 || !ValidId(parts[0]) || !ValidId(parts[1])) { *status = 400; *out = "bad id"; return true; }
        const std::wstring src = root + L"\\" + Widen(parts[0]), dst = root + L"\\" + Widen(parts[1]);
        if (GetFileAttributesW((src + L"\\stage.json").c_str()) == INVALID_FILE_ATTRIBUTES) { *status = 404; *out = "no stage"; return true; }
        if (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES) { *status = 409; *out = "that id is taken"; return true; }
        MakeDirs(dst);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((src + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                std::wstring w = fd.cFileName;
                std::string f(w.begin(), w.end());
                if (f == "stage.json" || ValidFile(f)) CopyFileW((src + L"\\" + w).c_str(), (dst + L"\\" + w).c_str(), TRUE);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        *out = "ok";
        return true;
    }
    // Share packages (editor, future-work item 22): GET /api/cstage-files/<id> -> ["stage.json","a.png",...] (the stage's own files)
    if (get && path.rfind("/api/cstage-files/", 0) == 0) {
        const std::string id = path.substr(18);
        if (!ValidId(id)) { *status = 400; *out = "bad id"; return true; }
        const std::wstring dir = root + L"\\" + Widen(id);
        std::string j = "[";
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) { *status = 404; *out = "no stage"; return true; }
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring w = fd.cFileName;
            std::string f(w.begin(), w.end());
            if (!(f == "stage.json" || ValidFile(f))) continue;
            j += std::string(j.size() > 1 ? "," : "") + "\"" + f + "\"";
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        *out = j + "]";
        *type = "application/json";
        return true;
    }    if (post && path.rfind("/api/cstage-del/", 0) == 0) {
        std::string id = path.substr(16);
        if (!ValidId(id)) { *status = 400; *out = "bad id"; return true; }
        const std::wstring dir = root + L"\\" + Widen(id);
        WIN32_FIND_DATAW fd;   // only the stage's own files: stage.json and its PNG images, then the folder
        HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                std::wstring w = fd.cFileName;
                std::string f(w.begin(), w.end());
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                if (f == "stage.json" || ValidFile(f)) DeleteFileW((dir + L"\\" + w).c_str());
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        RemoveDirectoryW(dir.c_str());
        *out = "ok";
        return true;
    }
    return false;
}
}  // namespace customstage
