// MvC2 Party Edition installer (future-work item 23, 2026-12-10; options per stage set + dark look 2026-12-16).
// One .exe: this program + the mod's files appended to it (src\tools\makeinstaller.ps1 writes the payload).
// Payload (at the end of the exe): records { u8 group, u16 path length, path (UTF-8, relative to the game folder,
// backslashes), u64 size in here, u8 codec, u64 size of the file, u32 CRC, data }, then a 16-byte trailer "MVC2PTY2" +
// u64 offset of the first record. Codecs (2026-12-17: 1.2 GB -> about 0.7): unpack.h; the big files are unpacked by several threads (Workers).
// Groups: 0 the mod (always), 1 our own stages, 2 X-Men COTA, 4 MSH, 5 XvSF, 6 MSHvSF, 7 MvC, 8 example (test) stages,
// 9 named palettes (party_palettes\named\<CH>\*.json, only files the player doesn't have yet), 10 extra music tracks
// (songs no stage uses, 2026-12-23) (each optional),
// 3 the 8-tile menu: a patch for the player's own menu.arc (menupatch.h, 2026-12-19; the original kept as menu.arc.orig), 255 meta (
// "built"). Rules: never overwrites a stage folder the player already has (their own edits win), never touches
// party.ini, the player's own palettes (party_palettes\<CH>) or presets; party_music files only when missing, and party_music\tracks.txt is merged
// (lines whose track id is missing are added). A payload file "party_stages\custom\<id>.recipe" (the decoded MvC2 stages,
// 2026-12-17; the arcade stages in groups 2, 4-7 since 2026-12-18) is rebuilt into party_stages\custom\<id>\ from the player's own
// game_50.arc / game_NN.arc (rebuild.h). Uninstall removes everything the mod added (all party* entries, the player's own content included; TheSplitScreenGuy 2026-12-17) and restores menu.arc.
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <winhttp.h>
#include <atomic>
#include <functional>
#include <tlhelp32.h>
#include <cstdint>
#include <cstdio>
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <filesystem>
#include <system_error>
#include "unpack.h"
#include "menupatch.h"
#include "thumbinstall.h"
#include "update.h"
#pragma comment(lib, "winhttp.lib")

namespace {
constexpr char kMagic[8] = {'M', 'V', 'C', '2', 'P', 'T', 'Y', '2'};
constexpr wchar_t kExeName[] = L"MarvelVsCapcomFightingCollection.exe";
constexpr int kAppId = 2634890;
enum { kCore = 0, kOurStages = 1, kCota = 2, kMenuArc = 3, kMsh = 4, kXvsf = 5, kMshvsf = 6, kMvc = 7, kExamples = 8, kPalettes = 9, kTracks = 10, kMeta = 255 };
enum { idPath = 100, idBrowse, idInstall, idUninstall, idClose, idLog, idUpYes, idUpNo, idUpNotes, idCard0 = 200 };

// The option cards: a stage set (group) or the shortcut (group -1).
struct Card { int group; const wchar_t* title; const wchar_t* blurb; const wchar_t* flag; bool on; HWND h; bool open = false; };   // open: the accordion (TheSplitScreenGuy 2026-12-16)
Card g_cards[] = {
    {kOurStages, L"Party Edition stages", L"Made with AI: these stages and their art were created with the help of Claude Code. Club Hotfoot, Undercity Nine, Tollforge Deep, Glitchlight Arcade, Titan...", L"/noours", true, nullptr},
    {kCota, L"Children of the Atom", L"The X-Men: COTA stages, rebuilt for MvC2", L"/nocota", true, nullptr},
    {kMsh, L"Marvel Super Heroes", L"The MSH stages, rebuilt for MvC2", L"/nomsh", true, nullptr},
    {kXvsf, L"X-Men vs. Street Fighter", L"The XvSF stages, rebuilt for MvC2", L"/noxvsf", true, nullptr},
    {kMshvsf, L"MSH vs. Street Fighter", L"The Marvel Super Heroes vs. SF stages, rebuilt for MvC2", L"/nomshvsf", true, nullptr},
    {kMvc, L"Marvel vs. Capcom", L"The MvC stages, rebuilt for MvC2", L"/nomvc", true, nullptr},
    {kExamples, L"Example stages", L"Small test stages that show stage features (in their own TEST tab)", L"/noexamples", true, nullptr},
    // (TheSplitScreenGuy 2026-12-16) about 30 named colour schemes per character, picked on the select screen after the player's own skins
    {kPalettes, L"Named palettes", L"About 30 ready-made colour schemes for every character, picked by name on the select screen (after your own skins)", L"/nopalettes", true, nullptr},
    // (TheSplitScreenGuy 2026-12-23) the songs that no stage uses (src\installer\extra-tracks.txt); a stage's own song comes with the stage
    {kTracks, L"Extra music tracks", L"Original songs that don't belong to a stage", L"/notracks", true, nullptr},
    {-1, L"Desktop shortcut", L"A desktop shortcut to the Party Editor, the mod's own editor. It runs in your web browser (a small tray icon keeps it going). In it you can build and edit custom stages (picture layers, 3D models, lights, triggers, breakable props, floor breaks) with a live preview, recolour fighters with skins and palettes, add your own music to stages, save team presets, and change the mod's settings. It works with or without the game running.", L"/noshortcut", true, nullptr},
    // (TheSplitScreenGuy 2026-12-16) off unless ticked / /replace: stages already there are moved to party_stages\replaced\<date>\ first
    {-2, L"Replace stages I already have", L"Your old copies are moved to party_stages\\replaced first", L"/replace", false, nullptr},
};
constexpr int kCards = int(sizeof(g_cards) / sizeof(g_cards[0]));
bool Wanted(int group) {
    for (const Card& c : g_cards) if (c.group == group) return c.on;
    return true;
}
struct GroupStat { std::set<std::wstring> stages; uint64_t bytes = 0; int files = 0; std::vector<std::wstring> names; };   // names: the stages' stage.json "name"s
std::map<int, GroupStat> g_stat;   // from the payload's headers (ScanPayload)
std::wstring g_built;              // meta "built"

HWND g_wnd, g_path, g_log, g_install, g_uninstall, g_close, g_browse;
std::wstring g_shortcutDir;   // test: /shortcutdir <folder> puts the shortcut there instead of the desktop
HFONT g_font, g_fTitle, g_fSub, g_fCard, g_fSmall, g_fSection;
HBRUSH g_bgBrush, g_editBrush;
bool g_installFailed = false;
bool g_silent = false;   // /install <folder> [/noours /nocota /nomsh /noxvsf /nomshvsf /nomvc /noexamples /nopalettes /notracks /noshortcut], /uninstall <folder>: no questions; the log goes to %TEMP%\MvC2PartySetup.log
bool g_busy = false;
double g_progress = -1;  // install progress 0..1 (-1 = no bar)
int g_dpi = 96;
int S(int v) { return MulDiv(v, g_dpi, 96); }

// Colours (COLORREF = 0x00BBGGRR)
constexpr COLORREF kBg = RGB(17, 19, 26), kPanel = RGB(28, 32, 42), kPanelOn = RGB(40, 22, 48), kEdge = RGB(52, 58, 74),
                   kPink = RGB(232, 28, 220), kBlue = RGB(102, 204, 255), kText = RGB(236, 238, 244), kMuted = RGB(150, 158, 176),
                   kEditBg = RGB(10, 12, 17);

std::wstring Widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}
void Log(const std::wstring& line) {
    int len = GetWindowTextLengthW(g_log);
    SendMessageW(g_log, EM_SETSEL, len, len);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>((line + L"\r\n").c_str()));
    UpdateWindow(g_log);
}
bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
bool ReadText(const std::wstring& p, std::string* out) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    out->resize(size_t(sz.QuadPart));
    DWORD got = 0;
    bool ok = sz.QuadPart == 0 || (ReadFile(h, out->data(), DWORD(sz.QuadPart), &got, nullptr) && got == sz.QuadPart);
    CloseHandle(h);
    return ok;
}
int64_t FileSize(const std::wstring& p) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a)) return -1;
    return (int64_t(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
}

// ---- finding the game: Steam's library folders, then appmanifest_2634890.acf -> steamapps\common\<installdir>
std::string VdfValue(const std::string& text, size_t from, const char* key) {   // "key"  "value" after `from`
    std::string k = std::string("\"") + key + "\"";
    size_t p = text.find(k, from);
    if (p == std::string::npos) return "";
    size_t a = text.find('"', p + k.size());
    if (a == std::string::npos) return "";
    std::string v;
    for (size_t i = a + 1; i < text.size() && text[i] != '"'; i++) {
        if (text[i] == '\\' && i + 1 < text.size()) i++;
        v += text[i];
    }
    return v;
}
std::wstring FindGame() {
    std::vector<std::wstring> libs;
    wchar_t buf[MAX_PATH];
    DWORD n = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, buf, &n) == ERROR_SUCCESS) libs.push_back(buf);
    n = sizeof(buf);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath", RRF_RT_REG_SZ, nullptr, buf, &n) == ERROR_SUCCESS) libs.push_back(buf);
    std::vector<std::wstring> all = libs;
    for (const auto& steam : libs) {
        std::string vdf;
        if (!ReadText(steam + L"\\steamapps\\libraryfolders.vdf", &vdf)) continue;
        for (size_t p = vdf.find("\"path\""); p != std::string::npos; p = vdf.find("\"path\"", p + 6)) {
            std::string v = VdfValue(vdf, p, "path");
            if (!v.empty()) all.push_back(Widen(v));
        }
    }
    for (auto lib : all) {
        for (auto& c : lib) if (c == L'/') c = L'\\';
        std::string acf;
        if (!ReadText(lib + L"\\steamapps\\appmanifest_" + std::to_wstring(kAppId) + L".acf", &acf)) continue;
        std::string dir = VdfValue(acf, 0, "installdir");
        std::wstring game = lib + L"\\steamapps\\common\\" + Widen(dir);
        if (!dir.empty() && Exists(game + L"\\" + kExeName)) return game;
    }
    return L"";
}
bool GameRunning() {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e{sizeof(e)};
    bool found = false;
    for (BOOL ok = Process32FirstW(s, &e); ok; ok = Process32NextW(s, &e))
        if (_wcsicmp(e.szExeFile, kExeName) == 0 || _wcsicmp(e.szExeFile, L"party_editor.exe") == 0) found = true;
    CloseHandle(s);
    return found;
}

// ---- the payload
struct Reader {
    HANDLE h = INVALID_HANDLE_VALUE;
    bool Open() {
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        h = CreateFileW(self, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER sz{}, pos{};
        GetFileSizeEx(h, &sz);
        pos.QuadPart = sz.QuadPart - 16;
        char t[16];
        DWORD got = 0;
        if (pos.QuadPart < 0 || !SetFilePointerEx(h, pos, nullptr, FILE_BEGIN) || !ReadFile(h, t, 16, &got, nullptr) || got != 16 ||
            memcmp(t, kMagic, 8) != 0)
            return false;
        uint64_t off;
        memcpy(&off, t + 8, 8);
        end = sz.QuadPart - 16;
        pos.QuadPart = int64_t(off);
        return SetFilePointerEx(h, pos, nullptr, FILE_BEGIN) != 0;
    }
    int64_t end = 0;
    bool Read(void* p, size_t n) {
        DWORD got = 0;
        return ReadFile(h, p, DWORD(n), &got, nullptr) && got == n;
    }
    int64_t Pos() {
        LARGE_INTEGER z{}, p{};
        SetFilePointerEx(h, z, &p, FILE_CURRENT);
        return p.QuadPart;
    }
    void Skip(uint64_t n) {
        LARGE_INTEGER d;
        d.QuadPart = int64_t(n);
        SetFilePointerEx(h, d, nullptr, FILE_CURRENT);
    }
    // One record's head: the data (size bytes) follows.
    struct Rec { uint8_t grp = 0, codec = 0; std::string path; uint64_t size = 0, full = 0; uint32_t crc = 0; };
    bool Next(Rec& q) {
        uint16_t n;
        if (!Read(&q.grp, 1) || !Read(&n, 2)) return false;
        q.path.assign(n, '\0');
        return Read(q.path.data(), n) && Read(&q.size, 8) && Read(&q.codec, 1) && Read(&q.full, 8) && Read(&q.crc, 4) && int64_t(q.size) <= end - Pos();
    }
    // The whole file (not for pictures), unpacked and checked.
    bool Data(const Rec& q, rebuild::Bytes& out) {
        rebuild::Bytes b(size_t(q.size));
        return Read(b.data(), b.size()) && unpack::ToBytes(q.codec, b.data(), b.size(), size_t(q.full), q.crc, out);
    }
    ~Reader() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};
// Unpacks and writes the files on several threads (pictures take the time). At most ~96 MB of packed data waits.
class Workers {
    struct Job { uint8_t codec; uint64_t full; uint32_t crc; rebuild::Bytes data; std::wstring path, rel; };
    std::deque<Job> jobs_;
    std::vector<std::thread> threads_;
    std::mutex m_;
    std::condition_variable more_, room_;
    size_t waiting_ = 0;
    bool done_ = false;
    void Run() {
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        IWICImagingFactory* wic = nullptr;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        for (;;) {
            Job j;
            {
                std::unique_lock<std::mutex> l(m_);
                more_.wait(l, [&] { return done_ || !jobs_.empty(); });
                if (jobs_.empty()) break;
                j = std::move(jobs_.front());
                jobs_.pop_front();
            }
            bool ok = false;
            try {
                if (j.codec == 3 || j.codec == 4) ok = wic && unpack::PictureToFile(wic, j.codec, j.data.data(), j.data.size(), j.crc, j.path);
                else {
                    rebuild::Bytes out;
                    ok = unpack::ToBytes(j.codec, j.data.data(), j.data.size(), size_t(j.full), j.crc, out) && rebuild::WriteFileAll(j.path, out.data(), out.size());
                }
            } catch (const std::bad_alloc&) {}
            std::lock_guard<std::mutex> l(m_);
            waiting_ -= j.data.size();
            if (ok) written++; else failed.push_back(j.rel);
            room_.notify_all();
        }
        if (wic) wic->Release();
        if (com) CoUninitialize();
    }
public:
    int written = 0;
    std::vector<std::wstring> failed;
    void Add(const Reader::Rec& q, rebuild::Bytes&& data, const std::wstring& path, const std::wstring& rel) {
        if (threads_.empty()) {
            rebuild::Crc32(nullptr, 0);   // (its table, before the threads need it)
            const unsigned n = std::thread::hardware_concurrency();
            for (unsigned i = 0; i < (n < 2 ? 2u : n > 8 ? 8u : n); i++) threads_.emplace_back([this] { Run(); });
        }
        std::unique_lock<std::mutex> l(m_);
        while (waiting_ > (96u << 20)) {
            room_.wait_for(l, std::chrono::milliseconds(50));
            l.unlock(); PumpNow(); l.lock();
        }
        waiting_ += data.size();
        jobs_.push_back({q.codec, q.full, q.crc, std::move(data), path, rel});
        more_.notify_one();
    }
    void Finish() {   // everything written; written and failed can be read then
        {
            std::unique_lock<std::mutex> l(m_);
            while (waiting_ > 0) { room_.wait_for(l, std::chrono::milliseconds(50)); l.unlock(); PumpNow(); l.lock(); }
            done_ = true;
        }
        more_.notify_all();
        for (auto& t : threads_) t.join();
        threads_.clear();
    }
    static void PumpNow();
    ~Workers() { Finish(); }
};
bool MakeDirs(const std::wstring& fileOrDir, bool isFile) {
    std::wstring d = isFile ? fileOrDir.substr(0, fileOrDir.find_last_of(L'\\')) : fileOrDir;
    int r = SHCreateDirectoryExW(nullptr, d.c_str(), nullptr);
    return r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS;
}
// ---- the Party Editor's desktop shortcut (TheSplitScreenGuy 2026-12-10), with its own icon (party_editor\party_editor.ico)
constexpr wchar_t kShortcutName[] = L"MvC2 Party Editor.lnk";
std::wstring ShortcutPath() {
    if (!g_shortcutDir.empty()) return g_shortcutDir + L"\\" + kShortcutName;
    PWSTR desk = nullptr;
    std::wstring p;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desk)) && desk) p = std::wstring(desk) + L"\\" + kShortcutName;
    CoTaskMemFree(desk);
    return p;
}
bool MakeShortcut(const std::wstring& game) {
    const std::wstring lnk = ShortcutPath();
    if (lnk.empty()) return false;
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&sl)))) return false;
    sl->SetPath((game + L"\\party_editor.exe").c_str());
    sl->SetWorkingDirectory(game.c_str());
    sl->SetDescription(L"MvC2 Party Edition editor: skins, stages, music, presets (works with or without the game running)");
    const std::wstring ico = game + L"\\party_editor\\party_editor.ico";
    sl->SetIconLocation(Exists(ico) ? ico.c_str() : (game + L"\\party_editor.exe").c_str(), 0);
    IPersistFile* pf = nullptr;
    bool ok = SUCCEEDED(sl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&pf))) && SUCCEEDED(pf->Save(lnk.c_str(), TRUE));
    if (pf) pf->Release();
    sl->Release();
    return ok;
}
// Removes our shortcut only when it points into this game folder.
void RemoveShortcut(const std::wstring& game) {
    const std::wstring lnk = ShortcutPath();
    if (lnk.empty() || !Exists(lnk)) return;
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&sl)))) return;
    IPersistFile* pf = nullptr;
    wchar_t target[MAX_PATH * 2] = {};
    if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&pf))) && SUCCEEDED(pf->Load(lnk.c_str(), STGM_READ)))
        sl->GetPath(target, MAX_PATH * 2, nullptr, 0);
    if (pf) pf->Release();
    sl->Release();
    if (_wcsicmp(target, (game + L"\\party_editor.exe").c_str()) == 0 && DeleteFileW(lnk.c_str())) Log(L"Removed the Party Editor shortcut.");
}

bool IsRecipe(const std::wstring& rel) { return rel.size() > 7 && rel.compare(rel.size() - 7, 7, L".recipe") == 0; }
// Stage folder of a payload path "party_stages\custom\<id>\file" or "party_stages\custom\<id>.recipe" ("" otherwise).
std::wstring StageOf(const std::wstring& rel) {
    const std::wstring pre = L"party_stages\\custom\\";
    if (rel.compare(0, pre.size(), pre) != 0) return L"";
    size_t s = rel.find(L'\\', pre.size());
    if (s == std::wstring::npos && IsRecipe(rel)) s = rel.size() - 7;
    return s == std::wstring::npos ? L"" : rel.substr(pre.size(), s - pre.size());
}

// What's inside (headers only): stages and bytes per group, the build date.
void ScanPayload() {
    Reader r;
    if (!r.Open()) return;
    Reader::Rec q;
    rebuild::Bytes v;
    while (r.Pos() < r.end) {
        if (!r.Next(q)) return;
        const std::string& p8 = q.path;
        const int grp = q.grp;
        const uint64_t size = q.full;   // (the cards show the size on the disk)
        if (grp == kMeta) {
            if (!r.Data(q, v)) return;
            if (p8 == "built") g_built = Widen(std::string(v.begin(), v.end()));
            continue;
        }
        GroupStat& s = g_stat[grp];
        const std::wstring st = StageOf(Widen(p8));
        if (!st.empty() && IsRecipe(Widen(p8)) && grp != kCore) {   // an arcade stage's recipe (2026-12-18): its name and size are in its header
            if (!r.Data(q, v)) return;
            std::string name;
            uint64_t disk = 0;
            if (rebuild::RecipeInfo(v, name, disk)) { s.bytes += disk; s.names.push_back(Widen(name)); }
            else s.bytes += size;
            s.files++;
            s.stages.insert(st);
            continue;
        }
        s.bytes += size;
        if (grp == kTracks && p8 == "party_music\\tracks.txt") {   // "id|gain|name" lines: the songs' names
            if (!r.Data(q, v)) return;
            for (const std::string& n : rebuild::TrackNames(v)) s.names.push_back(Widen(n));
            continue;
        }
        s.files++;
        if (!st.empty()) s.stages.insert(st);
        if (!st.empty() && size < (1u << 20) && p8.size() > 11 && p8.compare(p8.size() - 11, 11, "\\stage.json") == 0) {
            if (!r.Data(q, v)) return;
            const std::string j(v.begin(), v.end());
            size_t k = j.find("\"name\"");
            if (k != std::string::npos && (k = j.find('"', j.find(':', k) + 1)) != std::string::npos) {
                const size_t e = j.find('"', k + 1);
                if (e != std::string::npos) s.names.push_back(Widen(j.substr(k + 1, e - k - 1)));
            }
            continue;
        }
        r.Skip(q.size);
    }
}

// Keeps the window alive (progress bar, log) during a long install.
void Pump() {
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
}
void Workers::PumpNow() { if (!g_silent) Pump(); }
RECT ProgressRect();
void SetProgress(double p) {
    g_progress = p;
    if (g_silent) return;
    RECT pr = ProgressRect();
    InvalidateRect(g_wnd, &pr, FALSE);
    Pump();
}

// party_music\tracks.txt: add the payload's lines whose track id ("id|gain|name") the player's file doesn't have.
void MergeTracks(const std::wstring& dst, const std::string& add) {
    std::string have;
    ReadText(dst, &have);
    std::set<std::string> ids;
    auto idOf = [](const std::string& line) { return line.substr(0, line.find('|')); };
    size_t a = 0;
    while (a < have.size()) {
        size_t e = have.find('\n', a);
        std::string l = have.substr(a, e == std::string::npos ? std::string::npos : e - a);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (!l.empty()) ids.insert(idOf(l));
        if (e == std::string::npos) break;
        a = e + 1;
    }
    std::string out = have;
    if (!out.empty() && out.back() != '\n') out += "\r\n";
    int added = 0;
    a = 0;
    while (a < add.size()) {
        size_t e = add.find('\n', a);
        std::string l = add.substr(a, e == std::string::npos ? std::string::npos : e - a);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (!l.empty() && !ids.count(idOf(l))) { out += l + "\r\n"; added++; ids.insert(idOf(l)); }
        if (e == std::string::npos) break;
        a = e + 1;
    }
    if (!added) return;
    MakeDirs(dst, true);
    if (FILE* f = _wfopen(dst.c_str(), L"wb")) { fwrite(out.data(), 1, out.size(), f); fclose(f); }
    Log(L"  added " + std::to_wstring(added) + L" music track(s) to the music list");
}

std::wstring GameFolder() {
    wchar_t g[MAX_PATH * 2];
    GetWindowTextW(g_path, g, MAX_PATH * 2);
    std::wstring game = g;
    while (!game.empty() && (game.back() == L'\\' || game.back() == L' ')) game.pop_back();
    return game;
}

// Deletes a folder that holds only files (our own half-built stage).
void RemoveFlatDir(const std::wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((dir + L"\\" + fd.cFileName).c_str());
    while (FindNextFileW(f, &fd));
    FindClose(f);
    RemoveDirectoryW(dir.c_str());
}

void Install() {
    const std::wstring game = GameFolder();
    if (!Exists(game + L"\\" + kExeName)) { Log(L"That folder has no " + std::wstring(kExeName) + L". Pick the Fighting Collection's folder."); return; }
    if (GameRunning()) { Log(L"Close the game (and the Party Editor) first, then press Install again."); return; }
    Reader r;
    if (!r.Open()) { Log(L"This installer is damaged (no files inside). Download it again."); return; }
    const int64_t first = r.Pos();
    // Stage folders that are there before we start are the player's: never written into.
    std::set<std::wstring> had, kept;
    int replaced = 0;
    std::wstring today;
    { SYSTEMTIME tm; GetLocalTime(&tm); wchar_t d[16]; swprintf_s(d, L"%04u-%02u-%02u", tm.wYear, tm.wMonth, tm.wDay); today = d; }
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((game + L"\\party_stages\\custom\\*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.') had.insert(fd.cFileName);
        while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    // First install over a vanilla game: the game's own dinput8 / xinput1_3 (if it had any) are kept as .orig.
    if (!Exists(game + L"\\party_editor.exe"))
        for (const wchar_t* dll : {L"dinput8.dll", L"xinput1_3.dll"})
            if (Exists(game + L"\\" + dll) && !Exists(game + L"\\" + dll + L".orig"))
                MoveFileW((game + L"\\" + dll).c_str(), (game + L"\\" + dll + L".orig").c_str());
    int files = 0, stagesNew = 0;
    std::set<std::wstring> newStages;
    Workers work;
    rebuild::Source source;   // the game's own MvC2 data, read when the first recipe comes
    int rebuilt = 0, recipesFailed = 0, hiddenBuiltin = 0;
    std::vector<std::wstring> thumbStages;   // rebuilt stages: their selector pictures are drawn at the end (thumbinstall.h)
    Log(L"Installing into " + game + L" ...");
    SetProgress(0);
    DWORD lastBar = GetTickCount();
    while (r.Pos() < r.end) {
        if (GetTickCount() - lastBar > 60) { lastBar = GetTickCount(); SetProgress(double(r.Pos() - first) / double(r.end - first)); }
        Reader::Rec q;
        if (!r.Next(q)) { Log(L"This installer is damaged. Download it again."); return; }
        const int grp = q.grp;
        const uint64_t size = q.full;   // the file's own size; q.size = what it takes in here
        const std::wstring rel = Widen(q.path);
        bool want = true;
        if (grp == kMeta) {
            rebuild::Bytes v;
            if (!r.Data(q, v)) { Log(L"This installer is damaged. Download it again."); return; }
            continue;
        }
        if (rel.find(L"..") != std::wstring::npos || rel.find(L':') != std::wstring::npos || rel.empty() || rel[0] == L'\\') want = false;
        if (grp != kCore && grp != kMenuArc && !Wanted(grp)) want = false;
        if (grp == kMenuArc) {   // (2026-12-19) the 8-tile Select Game menu: a patch applied to the player's own menu.arc (menupatch.h)
            rebuild::Bytes patch;
            if (!r.Data(q, patch)) { Log(L"This installer is damaged. Download it again."); return; }
            if (want) {
                std::string why;
                const int k = menupatch::Install(game + L"\\nativeDX11x64\\arc\\pc\\menu.arc", patch, why);
                if (k == 2) Log(L"  Select Game menu: the Party Edition tile is updated.");
                else if (k > 0) Log(L"  Select Game menu: the Party Edition tile is in (your own menu.arc is kept as menu.arc.orig).");
                else Log(L"  " + Widen(why) + (k == 0 ? L": the 8-tile menu is skipped (Party Edition is still on the list)." : L""));
            }
            continue;
        }
        const std::wstring stage = StageOf(rel);
        rebuild::Bytes blob;
        rebuild::Recipe recipe;
        const bool isRecipe = !stage.empty() && IsRecipe(rel);
        if (isRecipe) {   // read and checked before the player's own copy would be moved aside
            if (!r.Data(q, blob)) { Log(L"This installer is damaged. Download it again."); return; }
            q.size = 0;   // (nothing left to skip)
            if (want && (!had.count(stage) || Wanted(-2))) {
                if (!source.tried) { Log(L"  rebuilding stages from your game's own files ..."); Pump(); }
                std::wstring why;
                rebuild::Open(blob, source, game, recipe, why);
                if (!why.empty()) { Log(L"  skipped \"" + stage + L"\": " + why); recipesFailed++; want = false; }
            }
        }
        std::wstring movedTo;
        if (want && !stage.empty() && had.count(stage)) {
            if (Wanted(-2)) {   // replace: the player's copy moves to party_stages\replaced\<date>\<id> (then <id>-2, -3 ...)
                const std::wstring bdir = game + L"\\party_stages\\replaced\\" + today;
                MakeDirs(bdir, false);
                std::wstring to = bdir + L"\\" + stage;
                for (int k = 2; Exists(to); k++) to = bdir + L"\\" + stage + L"-" + std::to_wstring(k);
                if (MoveFileW((game + L"\\party_stages\\custom\\" + stage).c_str(), to.c_str())) { had.erase(stage); replaced++; movedTo = to; }
                else { want = false; if (kept.insert(stage).second) Log(L"  couldn't move your \"" + stage + L"\" aside (in use?): kept, not replaced"); }
            } else { want = false; if (kept.insert(stage).second) Log(L"  kept your own \"" + stage + L"\" (not replaced)"); }
        }
        const std::wstring dst = game + L"\\" + rel;
        if (want && _wcsicmp(rel.c_str(), L"party_music\\tracks.txt") == 0) {   // merged, never replaced
            rebuild::Bytes add;
            if (!r.Data(q, add)) { Log(L"This installer is damaged. Download it again."); return; }
            MergeTracks(dst, std::string(add.begin(), add.end()));
            continue;
        }
        if (want && rel.compare(0, 12, L"party_music\\") == 0 && Exists(dst)) want = false;   // the player's music stays
        if (want && grp == kPalettes && Exists(dst)) want = false;   // named palettes: only added, never overwritten
        if (!want) { r.Skip(q.size); continue; }
        if (isRecipe) {   // into a folder of its own first, so a half-built stage never gets the real name
            const std::wstring dir = game + L"\\party_stages\\custom\\" + stage, tmp = game + L"\\party_stages\\rebuilding-" + stage;
            RemoveFlatDir(tmp);
            MakeDirs(dir.substr(0, dir.find_last_of(L'\\')), false);
            std::wstring why = L"couldn't make its folder";
            int n = MakeDirs(tmp, false) ? rebuild::Build(recipe, tmp, why) : -1;
            if (n >= 0 && !MoveFileW(tmp.c_str(), dir.c_str())) { n = -1; why = L"couldn't move it into place"; }
            if (n >= 0) { files += n; rebuilt++; thumbStages.push_back(stage); if (newStages.insert(stage).second) stagesNew++; if (rebuild::HideReplacedBuiltin(game, stage) >= 0) hiddenBuiltin++; }
            else {
                RemoveFlatDir(tmp);
                recipesFailed++;
                Log(L"  couldn't rebuild \"" + stage + L"\": " + why);
                if (!movedTo.empty() && MoveFileW(movedTo.c_str(), dir.c_str())) { replaced--; Log(L"  (your own copy is back in its place)"); }
            }
            Pump();
            continue;
        }
        MakeDirs(dst, true);
        rebuild::Bytes data(size_t(q.size));
        if (!r.Read(data.data(), data.size())) { Log(L"Read error."); return; }
        work.Add(q, std::move(data), dst, rel);
        if (!stage.empty() && newStages.insert(stage).second) stagesNew++;
    }
    work.Finish();
    files += work.written;
    SetProgress(1);
    for (const std::wstring& x : work.failed) Log(L"  couldn't write " + x);
    if (!thumbStages.empty()) {   // the selector's pictures of the rebuilt stages, drawn here (the installer carries none)
        Log(L"  drawing the stage selector's pictures ...");
        Pump();
        int pics = 0, picsFailed = 0;
        for (const std::wstring& s : thumbStages) {
            std::string why;
            const int k = thumbinstall::Make(game, s, why);
            files += k;
            pics += k;
            if (!why.empty()) { picsFailed++; Log(L"  no selector picture for \"" + s + L"\": " + Widen(why)); }
            Pump();
        }
        Log(L"Drew " + std::to_wstring(pics) + L" stage selector pictures" + (picsFailed ? L" (" + std::to_wstring(picsFailed) + L" stages without one)." : L"."));
    }
    if (!work.failed.empty()) Log(L"NOTE: " + std::to_wstring(work.failed.size()) + L" files are missing (disk full, or a damaged download?). Run the installer again with \"Replace stages I already have\" ticked.");
    if (rebuilt) Log(L"Rebuilt " + std::to_wstring(rebuilt) + L" stages from your game's own files.");
    if (hiddenBuiltin) Log(L"The rebuilt MvC2 stages are on the stage selector's MVC2 tab in place of the game's own " + std::to_wstring(hiddenBuiltin) + L".");
    if (recipesFailed) Log(L"NOTE: " + std::to_wstring(recipesFailed) + L" stages couldn't be built from your game's own files (see above) and were left out; the rest of the mod works.");
    if (replaced) Log(L"Replaced " + std::to_wstring(replaced) + L" stages you had: your old copies are in party_stages\\replaced\\" + today + L".");
    g_installFailed = !work.failed.empty();
    Log((g_installFailed ? L"NOT COMPLETE: " : L"Done: ") + std::to_wstring(files) + L" files, " + std::to_wstring(stagesNew) + L" stages added.");
    if (Wanted(-1))
        Log(MakeShortcut(game) ? L"Added the \"MvC2 Party Editor\" shortcut to the desktop." : L"  couldn't make the desktop shortcut (the editor is party_editor.exe in the game folder)");
    if (g_installFailed) { Log(L"Some files couldn't be written: free some disk space (or close what is using them) and press Install again."); return; }
    Log(L"Start the game from Steam and pick \"Party Edition\" on the Select Game screen. The editor: party_editor.exe in the game folder.");
}

void Uninstall() {
    const std::wstring game = GameFolder();
    if (!Exists(game + L"\\" + kExeName)) { Log(L"That folder has no " + std::wstring(kExeName) + L"."); return; }
    if (GameRunning()) { Log(L"Close the game (and the Party Editor) first."); return; }
    if (!g_silent && MessageBoxW(g_wnd, L"Remove the Party Edition mod from this game folder?\n\nEverything it added goes, including your own stages, skins, music, presets and settings (the party_* folders and party.ini). This can't be undone.",
                    L"Uninstall", MB_OKCANCEL | MB_ICONWARNING) != IDOK)
        return;
    // Everything the mod adds goes (TheSplitScreenGuy 2026-12-17: "if someone uninstalls a mod ... they don't want anything about
    // the mod on their computer anymore"): the DLLs, padprobe, and every entry at the top of the game folder whose name
    // starts with "party" (party_stages, party_music, party_palettes, party_editor, party_cache, party_monitor,
    // party.ini and its .bak copies, party_presets.json, ...), the player's own content included, plus logs\ if it holds
    // party.log. Same in installer_linux.cpp.
    uintmax_t n = 0;
    bool failed = false;
    RemoveShortcut(game);
    for (const wchar_t* fl : {L"xinput1_3.dll", L"dinput8.dll", L"padprobe.exe"})
    {
        if (!Exists(game + L"\\" + fl)) continue;
        if (!menupatch::OurFile(game + L"\\" + fl)) { Log(L"  " + std::wstring(fl) + L" isn't this mod's file: left where it is."); continue; }
        if (DeleteFileW((game + L"\\" + fl).c_str())) n++; else { failed = true; Log(L"  couldn't remove " + std::wstring(fl)); }
    }
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((game + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do if (_wcsnicmp(fd.cFileName, L"party", 5) == 0) names.push_back(fd.cFileName); while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (Exists(game + L"\\logs\\party.log") || Exists(game + L"\\logs\\early.log")) names.push_back(L"logs");
    for (const std::wstring& name : names) {
        std::error_code ec;
        const uintmax_t k = std::filesystem::remove_all(std::filesystem::path(game + L"\\" + name), ec);
        if (ec) { failed = true; Log(L"  couldn't remove all of " + name + L" (is a file in it open?)"); }
        else n += k;
        Pump();
    }
    for (const wchar_t* dll : {L"dinput8.dll", L"xinput1_3.dll"})
        if (Exists(game + L"\\" + dll + L".orig")) MoveFileW((game + L"\\" + dll + L".orig").c_str(), (game + L"\\" + dll).c_str());
    const std::wstring arc = game + L"\\nativeDX11x64\\arc\\pc\\menu.arc";
    if (Exists(arc + L".orig") && !menupatch::OurMenu(arc)) { DeleteFileW((arc + L".orig").c_str()); Log(L"The game's menu.arc is already its own (updated by Steam?): left as it is."); }
    else if (Exists(arc + L".orig") && CopyFileW((arc + L".orig").c_str(), arc.c_str(), FALSE)) { DeleteFileW((arc + L".orig").c_str()); Log(L"Restored the game's own menu.arc."); }
    Log(L"Removed " + std::to_wstring(n) + L" files and folders: the mod and all its stages, music, skins and settings." + (failed ? L" Some couldn't be removed (see above)." : L""));
}

// ---- the look (2026-12-16: the TheSplitScreenGuy asked for a prettier installer). Everything but the two edit boxes is drawn here.
// Layout in 96-dpi units, scaled by S().
constexpr int kW = 760, kHeaderH = 112, kPad = 22, kCardW = (kW - 2 * kPad - 12) / 2, kCardH = 58, kCardGap = 8;
constexpr int kFolderY = kHeaderH + 18, kSectionY = kFolderY + 64, kCardsY = kSectionY + 24;
constexpr int kCardRows = (kCards + 1) / 2;
constexpr int kBarY = kCardsY + kCardRows * (kCardH + kCardGap) + 4, kLogY = kBarY + 18, kLogH = 72, kBtnY = kLogY + kLogH + 14, kH = kBtnY + 34 + 18;
int g_extra = 0;   // pixels the open cards add (Layout): everything below the cards moves down by it (negative = a small screen)
// Small screens (e177, a player's 1366x768 laptop 2026-12-28: the Install button was below the screen): the cards are in a
// panel that gets a scroll bar when the whole window wouldn't fit the work area; the buttons are always on the screen.
HWND g_panel = nullptr;
int g_scroll = 0, g_contentH = 0, g_panelH = 0, g_maxH = 0;   // g_maxH: /maxheight (test: a smaller work area)
RECT ProgressRect() { return RECT{S(kPad), S(kBarY) + g_extra, S(kW - kPad), S(kBarY + 8) + g_extra}; }

void Fill(HDC dc, const RECT& r, COLORREF c) { HBRUSH b = CreateSolidBrush(c); FillRect(dc, &r, b); DeleteObject(b); }
void RoundBox(HDC dc, const RECT& r, COLORREF fill, COLORREF edge, int rad, int penW = 1) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, penW, edge);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, rad, rad);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(b); DeleteObject(p);
}
void Text(HDC dc, const std::wstring& s, RECT r, HFONT f, COLORREF c, UINT fmt) {
    HGDIOBJ of = SelectObject(dc, f);
    SetTextColor(dc, c);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s.c_str(), int(s.size()), &r, fmt | DT_NOPREFIX);
    SelectObject(dc, of);
}
std::wstring Mb(uint64_t b) {
    const double mb = double(b) / (1024.0 * 1024.0);
    wchar_t t[32];
    swprintf_s(t, mb >= 10 ? L"%.0f MB" : L"%.1f MB", mb);
    return t;
}

// The header (TheSplitScreenGuy 2026-12-16: the P1 pink and P2 blue): a deep blue-to-magenta sweep with pink and blue slashes.
COLORREF Mix(COLORREF a, COLORREF b, double t) {
    return RGB(int(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t), int(GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t),
               int(GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t));
}
void PaintHeader(HDC dc, int w) {
    const int h = S(kHeaderH);
    for (int x = 0; x < w; x += 2) {   // horizontal gradient: deep P2 blue -> deep P1 magenta
        RECT s{x, 0, x + 2, h};
        Fill(dc, s, Mix(RGB(14, 34, 70), RGB(96, 8, 92), double(x) / w));
    }
    // diagonal slashes, right side
    for (int i = 0; i < 3; i++) {
        const int x0 = w - S(230) + S(i * 46);
        POINT pt[4] = {{x0, h}, {x0 + S(26), h}, {x0 + S(86), 0}, {x0 + S(60), 0}};
        HBRUSH b = CreateSolidBrush(i == 1 ? kBlue : kPink);
        HPEN p = CreatePen(PS_NULL, 0, 0);
        HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
        Polygon(dc, pt, 4);
        SelectObject(dc, ob); SelectObject(dc, op);
        DeleteObject(b); DeleteObject(p);
    }
    for (int x = 0; x < w; x += 2) {   // bottom edge: blue -> pink
        RECT bar{x, h - S(4), x + 2, h};
        Fill(dc, bar, Mix(kBlue, kPink, double(x) / w));
    }
    RECT t{S(kPad) + S(3), S(16) + S(3), w, S(70) + S(3)};
    Text(dc, L"MvC2 PARTY EDITION", t, g_fTitle, RGB(0, 0, 0), DT_LEFT | DT_SINGLELINE);
    t = RECT{S(kPad), S(16), w, S(70)};
    Text(dc, L"MvC2 PARTY EDITION", t, g_fTitle, kText, DT_LEFT | DT_SINGLELINE);
    RECT s2{S(kPad) + S(2), S(66), w - S(240), S(kHeaderH - 10)};
    Text(dc, L"Setup for MARVEL vs. CAPCOM Fighting Collection: Arcade Classics. The mod, the editor and the rebuilt MvC2 stages are always installed.",
         s2, g_fSub, RGB(214, 206, 230), DT_LEFT | DT_WORDBREAK);
    if (!g_built.empty()) {
        RECT plate{w - S(166), S(7), w - S(8), S(31)};   // (the text ran over the slashes)
        Fill(dc, plate, RGB(20, 16, 40));
        RECT bt{w - S(300), S(10), w - S(16), S(30)};
        Text(dc, L"Version " + Widen(PARTY_VERSION) + L"  \x00B7  " + g_built, bt, g_fSmall, kBlue, DT_RIGHT | DT_SINGLELINE);
    }
}

void Paint(HWND h) {
    PAINTSTRUCT ps;
    HDC wdc = BeginPaint(h, &ps);
    RECT cr;
    GetClientRect(h, &cr);
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP bm = CreateCompatibleBitmap(wdc, cr.right, cr.bottom);
    HGDIOBJ obm = SelectObject(dc, bm);
    Fill(dc, cr, kBg);
    PaintHeader(dc, cr.right);
    RECT l{S(kPad), S(kFolderY), cr.right, S(kFolderY + 20)};
    Text(dc, L"GAME FOLDER", l, g_fSection, kBlue, DT_LEFT | DT_SINGLELINE);
    l = RECT{S(kPad), S(kSectionY), cr.right - S(kPad), S(kSectionY + 20)};
    Text(dc, L"CHOOSE WHAT TO INSTALL", l, g_fSection, kBlue, DT_LEFT | DT_SINGLELINE);
    Text(dc, L"Stages you already have are kept unless Replace is ticked. Your skins, music and settings are kept.", l, g_fSmall, kMuted, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
    // About (TheSplitScreenGuy 2026-12-16): the credits, left of the buttons
    const int abR = S(kW - kPad - 3 * 120 - 30);
    RECT ab{S(kPad), S(kBtnY - 10) + g_extra, abR, S(kBtnY + 5) + g_extra};
    Text(dc, L"ABOUT", ab, g_fSection, kBlue, DT_LEFT | DT_SINGLELINE);
    ab = RECT{S(kPad), S(kBtnY + 5) + g_extra, abR, S(kBtnY + 21) + g_extra};
    Text(dc, L"Developed by Claude Code \x00B7 Directed by TheSplitScreenGuy", ab, g_fSmall, kMuted, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    ab = RECT{S(kPad), S(kBtnY + 21) + g_extra, abR, S(kBtnY + 37) + g_extra};
    Text(dc, L"Some sprites made with Gemini \x00B7 some music with ACE-Step", ab, g_fSmall, kMuted, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT pr = ProgressRect();
    if (g_progress >= 0) {
        RoundBox(dc, pr, kPanel, kPanel, S(8));
        RECT fill = pr;
        fill.right = pr.left + LONG((pr.right - pr.left) * (g_progress > 1 ? 1 : g_progress));
        if (fill.right > fill.left + S(8)) RoundBox(dc, fill, g_progress >= 1 ? kBlue : kPink, g_progress >= 1 ? kBlue : kPink, S(8));
    }
    BitBlt(wdc, 0, 0, cr.right, cr.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, obm);
    DeleteObject(bm);
    DeleteDC(dc);
    EndPaint(h, &ps);
}

// The accordion (TheSplitScreenGuy 2026-12-16: "some of the body text in the cards get cutoff"): a card whose text doesn't fit, or
// that has stages, gets an arrow; open, it shows the whole text and its stages' names, and the cards below move down.
std::wstring FullText(const Card& c) {
    std::wstring s = c.blurb;
    auto it = g_stat.find(c.group);
    if (c.group >= 0 && it != g_stat.end() && !it->second.names.empty()) {
        s += L"\n";
        for (size_t i = 0; i < it->second.names.size(); i++) s += (i ? L", " : L"") + it->second.names[i];
    }
    return s;
}
bool Expandable(const Card& c) {
    if (c.group >= 0) { auto it = g_stat.find(c.group); if (it != g_stat.end() && !it->second.names.empty()) return true; }
    HDC dc = GetDC(g_wnd);
    HGDIOBJ of = SelectObject(dc, g_fSmall);
    SIZE sz{};
    GetTextExtentPoint32W(dc, c.blurb, int(wcslen(c.blurb)), &sz);
    SelectObject(dc, of);
    ReleaseDC(g_wnd, dc);
    return sz.cx > S(kCardW) - S(46) - S(12);
}
int CardH(const Card& c, int width) {   // width: the card's (an open card spans both columns)
    if (!c.open) return S(kCardH);
    const std::wstring s = FullText(c);
    RECT r{0, 0, width - S(46) - S(36), 0};
    HDC dc = GetDC(g_wnd);
    HGDIOBJ of = SelectObject(dc, g_fSmall);
    DrawTextW(dc, s.c_str(), int(s.size()), &r, DT_LEFT | DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX);
    SelectObject(dc, of);
    ReleaseDC(g_wnd, dc);
    const int h = S(31) + (r.bottom - r.top) + S(12);
    return h > S(kCardH) ? h : S(kCardH);
}
// Cards in rows of two; the open card (one at a time) gets a row of its own across both columns. Then the bar, log,
// buttons and the window follow (the window moves up if it would run off the screen).
void PlaceCards(bool measure) {   // measure: only g_contentH
    int y = 0;
    auto put = [&](Card& c, int x, int w, int h) {
        if (!measure) SetWindowPos(c.h, nullptr, x, y - g_scroll, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    };
    for (int i = 0; i < kCards;) {
        if (g_cards[i].open) {
            const int h = CardH(g_cards[i], S(kW - 2 * kPad));
            put(g_cards[i], 0, S(kW - 2 * kPad), h);
            y += h + S(kCardGap);
            i++;
            continue;
        }
        put(g_cards[i], 0, S(kCardW), S(kCardH));
        if (i + 1 < kCards && !g_cards[i + 1].open) {
            put(g_cards[i + 1], S(kCardW + 12), S(kCardW), S(kCardH));
            i += 2;
        } else i++;
        y += S(kCardH + kCardGap);
    }
    g_contentH = y;
}
void ScrollTo(int pos) {
    pos = (std::max)(0, (std::min)(pos, g_contentH - g_panelH));
    SCROLLINFO si{sizeof(si), SIF_ALL, 0, (std::max)(0, g_contentH - 1), UINT(g_panelH), pos, 0};   // (hides the bar when everything fits)
    SetScrollInfo(g_panel, SB_VERT, &si, TRUE);
    g_scroll = pos;
    PlaceCards(false);
    RedrawWindow(g_panel, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}
void ShowCard(const Card& c) {   // scroll until the card is in view
    RECT r;
    GetWindowRect(c.h, &r);
    MapWindowPoints(nullptr, g_panel, reinterpret_cast<POINT*>(&r), 2);
    if (r.top < 0 || r.bottom - r.top > g_panelH) ScrollTo(g_scroll + r.top);
    else if (r.bottom > g_panelH) ScrollTo(g_scroll + r.bottom - g_panelH);
}
LRESULT CALLBACK PanelProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_COMMAND: case WM_DRAWITEM: return SendMessageW(g_wnd, m, w, l);
    case WM_MOUSEWHEEL: ScrollTo(g_scroll - GET_WHEEL_DELTA_WPARAM(w) * S(kCardH + kCardGap) / WHEEL_DELTA); return 0;
    case WM_VSCROLL: {
        SCROLLINFO si{sizeof(si), SIF_TRACKPOS};
        GetScrollInfo(h, SB_VERT, &si);
        const int row = S(kCardH + kCardGap);
        switch (LOWORD(w)) {
        case SB_LINEUP: ScrollTo(g_scroll - row); break;
        case SB_LINEDOWN: ScrollTo(g_scroll + row); break;
        case SB_PAGEUP: ScrollTo(g_scroll - g_panelH); break;
        case SB_PAGEDOWN: ScrollTo(g_scroll + g_panelH); break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: ScrollTo(si.nTrackPos); break;
        case SB_TOP: ScrollTo(0); break;
        case SB_BOTTOM: ScrollTo(g_contentH); break;
        }
        return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}
void Layout() {
    PlaceCards(true);
    const int cards = S(kCardsY + kCardRows * (kCardH + kCardGap)) - S(kCardsY);
    MONITORINFO wa{sizeof(wa)};
    GetMonitorInfoW(MonitorFromWindow(g_wnd, MONITOR_DEFAULTTONEAREST), &wa);
    RECT fr{0, 0, 0, 0};
    AdjustWindowRect(&fr, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    const int workH = g_maxH > 0 ? g_maxH : int(wa.rcWork.bottom - wa.rcWork.top);
    const int room = workH - int(fr.bottom - fr.top) - (S(kH) - cards);
    g_panelH = (std::min)(g_contentH, (std::max)(room, S(kCardH + kCardGap)));
    g_extra = g_panelH - cards;
    SetWindowPos(g_panel, nullptr, S(kPad), S(kCardsY), S(kW - kPad), g_panelH, SWP_NOZORDER | SWP_NOACTIVATE);
    ScrollTo(g_scroll);
    SetWindowPos(g_log, nullptr, S(kPad), S(kLogY) + g_extra, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(g_install, nullptr, S(kW - kPad - 3 * 120 - 20), S(kBtnY) + g_extra, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(g_uninstall, nullptr, S(kW - kPad - 2 * 120 - 10), S(kBtnY) + g_extra, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(g_close, nullptr, S(kW - kPad - 120), S(kBtnY) + g_extra, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
    RECT rc{0, 0, S(kW), S(kH) + g_extra};
    AdjustWindowRect(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    RECT wr;
    GetWindowRect(g_wnd, &wr);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(g_wnd, MONITOR_DEFAULTTONEAREST), &mi);
    int top = wr.top;
    const int wh = rc.bottom - rc.top;
    if (top + wh > mi.rcWork.bottom) top = (std::max)(LONG(mi.rcWork.top), mi.rcWork.bottom - wh);
    SetWindowPos(g_wnd, nullptr, wr.left, top, rc.right - rc.left, wh, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(g_wnd, nullptr, TRUE);
    for (Card& c : g_cards) InvalidateRect(c.h, nullptr, FALSE);
}
// An option card: a tick box, the title, what's in it and its size. On = crimson panel with a red edge.
void DrawCard(const DRAWITEMSTRUCT* d, const Card& c) {
    HDC dc = d->hDC;
    RECT r = d->rcItem;
    Fill(dc, r, kBg);
    const bool on = c.on, dis = (d->itemState & ODS_DISABLED) != 0;
    RoundBox(dc, r, on ? kPanelOn : kPanel, on ? kPink : kEdge, S(10), on ? S(2) : 1);
    RECT box{r.left + S(14), r.top + S(16), r.left + S(14) + S(20), r.top + S(16) + S(20)};
    RoundBox(dc, box, on ? kPink : kEditBg, on ? kPink : kEdge, S(5));
    if (on) {   // tick
        HPEN p = CreatePen(PS_SOLID, S(3), kText);
        HGDIOBJ op = SelectObject(dc, p);
        MoveToEx(dc, box.left + S(4), box.top + S(10), nullptr);
        LineTo(dc, box.left + S(8), box.top + S(14));
        LineTo(dc, box.left + S(16), box.top + S(5));
        SelectObject(dc, op);
        DeleteObject(p);
    }
    std::wstring sub = c.blurb;
    if (c.group >= 0) {
        auto it = g_stat.find(c.group);
        const size_t n = it == g_stat.end() ? 0 : it->second.stages.size();
        const uint64_t b = it == g_stat.end() ? 0 : it->second.bytes;
        std::wstring meta = c.group == kPalettes ? std::to_wstring(it == g_stat.end() ? 0 : it->second.files) + L" palettes  \x00B7  " + Mb(b)
                          : c.group == kTracks ? std::to_wstring(it == g_stat.end() ? 0 : it->second.files) + L" songs  \x00B7  " + Mb(b)
                                                 : std::to_wstring(n) + (n == 1 ? L" stage" : L" stages") + L"  \x00B7  " + Mb(b);
        RECT mr{r.left + S(46), r.top + S(9), r.right - S(12), r.top + S(29)};
        Text(dc, meta, mr, g_fSmall, on ? kBlue : kMuted, DT_RIGHT | DT_SINGLELINE);
    }
    RECT tr{r.left + S(46), r.top + S(8), r.right - S(c.group >= 0 ? 120 : 12), r.top + S(30)};
    Text(dc, c.title, tr, g_fCard, dis ? kMuted : kText, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    const bool more = Expandable(c);
    if (c.open) sub = FullText(c);
    RECT sr{r.left + S(46), r.top + S(31), r.right - S(more ? 36 : 12), r.bottom - S(6)};
    Text(dc, sub, sr, g_fSmall, kMuted, c.open ? DT_LEFT | DT_WORDBREAK : DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (more) {   // the accordion arrow: down = closed, up = open
        const int cx = r.right - S(20), cy = r.top + S(39), k = S(5);
        HPEN p = CreatePen(PS_SOLID, S(2), on ? kBlue : kMuted);
        HGDIOBJ op = SelectObject(dc, p);
        MoveToEx(dc, cx - k, cy + (c.open ? k / 2 : -k / 2), nullptr);
        LineTo(dc, cx, cy + (c.open ? -k / 2 : k / 2));
        LineTo(dc, cx + k + 1, cy + (c.open ? k / 2 + 1 : -k / 2 - 1));
        SelectObject(dc, op);
        DeleteObject(p);
    }
    if (d->itemState & ODS_FOCUS) {
        RECT fr = r;
        InflateRect(&fr, -S(4), -S(4));
        SetTextColor(dc, kText);
        DrawFocusRect(dc, &fr);
    }
}
// Buttons: Install = red, the others = dark with an edge.
void DrawButton(const DRAWITEMSTRUCT* d) {
    HDC dc = d->hDC;
    RECT r = d->rcItem;
    Fill(dc, r, kBg);
    const bool primary = d->CtlID == idInstall || d->CtlID == idUpYes, down = (d->itemState & ODS_SELECTED) != 0, dis = (d->itemState & ODS_DISABLED) != 0;
    COLORREF fill = primary ? (down ? RGB(180, 16, 170) : kPink) : (down ? kEdge : kPanel);
    if (dis) fill = kPanel;
    RoundBox(dc, r, fill, primary && !dis ? fill : kEdge, S(8));
    wchar_t t[64];
    GetWindowTextW(d->hwndItem, t, 64);
    Text(dc, t, r, g_fCard, dis ? kMuted : kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (d->itemState & ODS_FOCUS) { RECT fr = r; InflateRect(&fr, -S(4), -S(4)); DrawFocusRect(dc, &fr); }
}

void SetBusy(bool b) {
    g_busy = b;
    for (HWND w : {g_install, g_uninstall, g_close, g_browse}) EnableWindow(w, !b);
    for (Card& c : g_cards) EnableWindow(c.h, !b);
}

// ---- Updates (TheSplitScreenGuy 2026-12-29): "it should show if theres a new version if u run it, and the release notes, and an option to
// install". When the window opens, a thread asks GitHub for the releases (update.h). A newer one: a window with its notes and
// "Download"; the new setup is saved next to this one (else the Downloads folder / %TEMP%), checked against GitHub's SHA-256 and
// started with the same game folder and options. No internet: one line in the log, nothing else.
constexpr UINT kMsgChecked = WM_APP + 1, kMsgDownloaded = WM_APP + 2;
constexpr wchar_t kAgent[] = L"MvC2PartySetup";
update::Info g_up;
std::string g_upUrl = update::kReleases, g_upMine = PARTY_VERSION, g_upDownloads = update::kDownloads;   // (/uptest: a test server)
std::atomic<bool> g_cancel{false}, g_downloading{false};
std::atomic<uint64_t> g_got{0};
std::thread g_upThread;
std::wstring g_newSetup, g_upError;
HWND g_upWnd = nullptr;

// GET url from byte `from` on. sink gets the data (restart = the server sent the whole file again); false from it stops.
bool HttpGet(const std::wstring& url, uint64_t from, const std::function<bool(const void*, size_t, bool restart)>& sink) {
    wchar_t host[256], path[2048];
    URL_COMPONENTS u{sizeof(u)};
    u.lpszHostName = host; u.dwHostNameLength = 256;
    u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) return false;
    HINTERNET s = WinHttpOpen(kAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(kAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    DWORD tls = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls, sizeof(tls));
    WinHttpSetTimeouts(s, 8000, 8000, 15000, 30000);
    bool ok = false;
    HINTERNET c = WinHttpConnect(s, host, u.nPort, 0);
    HINTERNET q = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    wchar_t range[64] = L"";
    if (from) swprintf_s(range, L"Range: bytes=%llu-", static_cast<unsigned long long>(from));
    if (q && WinHttpSendRequest(q, from ? range : WINHTTP_NO_ADDITIONAL_HEADERS, from ? DWORD(-1) : 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(q, nullptr)) {
        DWORD code = 0, n = sizeof(code);
        WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &n, WINHTTP_NO_HEADER_INDEX);
        if (code == 200 || (code == 206 && from)) {
            bool restart = from && code == 200;
            std::vector<uint8_t> b(1 << 18);
            for (ok = true;;) {
                DWORD got = 0;
                if (!WinHttpReadData(q, b.data(), DWORD(b.size()), &got)) { ok = false; break; }
                if (!got) break;
                if (!sink(b.data(), got, restart)) { ok = false; break; }
                restart = false;
            }
        }
    }
    if (q) WinHttpCloseHandle(q);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}
void CheckForUpdate() {   // (thread)
    std::string body;
    const bool got = HttpGet(Widen(g_upUrl), 0, [&](const void* d, size_t n, bool) { body.append(static_cast<const char*>(d), n); return body.size() < (8u << 20); });
    wchar_t self[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, self, MAX_PATH * 2);
    if (got) g_up = update::Read(body, g_upMine, true, uint64_t(FileSize(self)), g_upDownloads);
    PostMessageW(g_wnd, kMsgChecked, 0, 0);
}
// Where the new setup goes: this one's folder if it can be written, else %TEMP%.
std::wstring NewSetupPath() {
    wchar_t self[MAX_PATH * 2], tmp[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH * 2);
    std::wstring dir = self;
    dir.resize(dir.find_last_of(L'\\') + 1);
    const std::wstring name = L"MvC2PartySetup-" + Widen(g_up.version) + L".exe";
    HANDLE t = CreateFileW((dir + name + L".part").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (t != INVALID_HANDLE_VALUE) { CloseHandle(t); return dir + name; }
    GetTempPathW(MAX_PATH, tmp);
    return tmp + name;
}
void DownloadUpdate() {   // (thread)
    const std::wstring part = g_newSetup + L".part";
    HANDLE f = CreateFileW(part.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) g_upError = L"The new setup can't be saved in " + g_newSetup.substr(0, g_newSetup.find_last_of(L'\\')) + L".";
    else {
        update::Sha256 sha;
        uint64_t at = 0;
        bool diskFull = false;
        for (int tries = 0; tries < 8 && at < g_up.size && !g_cancel && !diskFull; tries++) {   // (a dropped connection goes on where it stopped)
            if (tries) for (int i = 0; i < 20 && !g_cancel; i++) Sleep(100);
            const uint64_t before = at;
            HttpGet(Widen(g_up.url), at, [&](const void* d, size_t n, bool restart) {
                if (restart) { SetFilePointer(f, 0, nullptr, FILE_BEGIN); SetEndOfFile(f); sha = update::Sha256(); at = 0; }
                DWORD w = 0;
                if (!WriteFile(f, d, DWORD(n), &w, nullptr) || w != n) { diskFull = true; return false; }
                sha.Add(d, n);
                at += n;
                g_got = at;
                return !g_cancel && at <= g_up.size;
            });
            if (at > before + (4u << 20)) tries = 0;
        }
        CloseHandle(f);
        if (g_cancel) g_upError = L"Download cancelled.";
        else if (diskFull) g_upError = L"The new setup couldn't be written: is the drive full?";
        else if (at != g_up.size) g_upError = L"The download stopped. Try again, or get it from " + Widen(update::kPage) + L".";
        else if (sha.Hex() != g_up.sha256) g_upError = L"The downloaded file isn't the one on GitHub, so it was thrown away. Try again.";
        else if (!MoveFileExW(part.c_str(), g_newSetup.c_str(), MOVEFILE_REPLACE_EXISTING)) g_upError = L"The new setup couldn't be saved as " + g_newSetup + L".";
        if (!g_upError.empty()) DeleteFileW(part.c_str());
    }
    PostMessageW(g_wnd, kMsgDownloaded, 0, 0);
}
void StartDownload() {
    if (g_busy) return;
    if (g_up.sha256.empty()) {   // nothing to check the file against: never started
        Log(L"GitHub lists no checksum for the new version, so it isn't downloaded from here. Get it from " + Widen(update::kPage) + L".");
        return;
    }
    g_newSetup = NewSetupPath();
    ULARGE_INTEGER room{};
    const std::wstring dir = g_newSetup.substr(0, g_newSetup.find_last_of(L'\\') + 1);
    if (GetDiskFreeSpaceExW(dir.c_str(), &room, nullptr, nullptr) && room.QuadPart < g_up.size + (64ull << 20)) {
        DeleteFileW((g_newSetup + L".part").c_str());
        Log(L"Not enough space for the download: it needs " + Mb(g_up.size) + L", " + dir + L" has " + Mb(room.QuadPart) + L" free.");
        return;
    }
    g_upError.clear();
    g_got = 0;
    g_cancel = false;
    g_downloading = true;
    SetBusy(true);
    SetWindowTextW(g_close, L"Cancel");
    EnableWindow(g_close, TRUE);
    Log(L"Downloading version " + Widen(g_up.version) + L" (" + Mb(g_up.size) + L") to " + g_newSetup);
    if (g_upThread.joinable()) g_upThread.join();
    SetTimer(g_wnd, 1, 200, nullptr);
    g_upThread = std::thread(DownloadUpdate);
}
void Downloaded() {
    KillTimer(g_wnd, 1);
    if (g_upThread.joinable()) g_upThread.join();
    g_downloading = false;
    SetWindowTextW(g_close, L"Close");
    SetBusy(false);
    if (!g_upError.empty()) { SetProgress(-1); Log(g_upError); return; }
    SetProgress(1);
    std::wstring args;
    if (Exists(GameFolder() + L"\\" + kExeName)) args = L"/folder \"" + GameFolder() + L"\"";
    for (const Card& c : g_cards) if (c.on == (c.group == -2)) args += std::wstring(L" ") + c.flag;
    SHELLEXECUTEINFOW x{sizeof(x)};
    x.hwnd = g_wnd;
    x.lpFile = g_newSetup.c_str();
    x.lpParameters = args.c_str();
    x.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&x)) DestroyWindow(g_wnd);
    else Log(L"Downloaded. Start it yourself: " + g_newSetup);
}
constexpr int kUpW = 600, kUpH = 440;
LRESULT CALLBACK UpdateProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        Fill(dc, r, kBg);
        RECT t{S(20), S(14), r.right - S(20), S(40)};
        Text(dc, L"Version " + Widen(g_up.version) + L" is out", t, g_fCard, kBlue, DT_LEFT | DT_SINGLELINE);
        t = RECT{S(20), S(38), r.right - S(20), S(60)};
        Text(dc, L"You are running the setup of version " + Widen(g_upMine) + L". What's new:", t, g_font, kText, DT_LEFT | DT_SINGLELINE);
        t = RECT{S(20), r.bottom - S(46), r.right - S(290), r.bottom - S(12)};
        Text(dc, Mb(g_up.size) + L" from GitHub. The new setup opens when it's done.", t, g_fSmall, kMuted, DT_LEFT | DT_WORDBREAK);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_DRAWITEM: DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(l)); return TRUE;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
        SetTextColor(reinterpret_cast<HDC>(w), kText);
        SetBkColor(reinterpret_cast<HDC>(w), kEditBg);
        return reinterpret_cast<LRESULT>(g_editBrush);
    case WM_COMMAND:
        if (HIWORD(w) != BN_CLICKED || (LOWORD(w) != idUpYes && LOWORD(w) != idUpNo && LOWORD(w) != IDCANCEL)) break;
        {
            const bool yes = LOWORD(w) == idUpYes;
            SendMessageW(h, WM_CLOSE, 0, 0);
            if (yes) StartDownload();
        }
        return 0;
    case WM_CLOSE:
        EnableWindow(g_wnd, TRUE);   // (before it goes: Windows then activates the main window)
        g_upWnd = nullptr;
        DestroyWindow(h);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
void ShowUpdate() {
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = UpdateProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"MvC2PartyUpdate";
    RegisterClassW(&wc);
    const DWORD st = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    RECT rc{0, 0, S(kUpW), S(kUpH)}, o;
    AdjustWindowRect(&rc, st, FALSE);
    GetWindowRect(g_wnd, &o);
    const int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    g_upWnd = CreateWindowW(wc.lpszClassName, L"New version", st, (o.left + o.right - ww) / 2, (std::max)(0L, (o.top + o.bottom - wh) / 2), ww, wh, g_wnd, nullptr, inst, nullptr);
    if (!g_upWnd) return;
    std::wstring notes;
    for (wchar_t c : Widen(g_up.notes)) { if (c == L'\n') notes += L'\r'; notes += c; }
    auto ctl = [&](const wchar_t* cls, const std::wstring& text, DWORD style, int x, int y, int w, int h, int id) {
        HWND c = CreateWindowExW(0, cls, text.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, S(x), S(y), S(w), S(h), g_upWnd, reinterpret_cast<HMENU>(INT_PTR(id)), inst, nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
        return c;
    };
    HWND e = ctl(L"EDIT", notes, ES_MULTILINE | ES_READONLY | WS_VSCROLL, 20, 66, kUpW - 40, kUpH - 66 - 60, idUpNotes);
    SendMessageW(e, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(S(10), S(10)));
    HWND yes = ctl(L"BUTTON", L"Download", BS_OWNERDRAW, kUpW - 20 - 170, kUpH - 46, 170, 34, idUpYes);
    ctl(L"BUTTON", L"Not now", BS_OWNERDRAW, kUpW - 30 - 170 - 90, kUpH - 46, 90, 34, idUpNo);
    EnableWindow(g_wnd, FALSE);
    ShowWindow(g_upWnd, SW_SHOW);
    SetFocus(yes);
}
void Checked() {
    if (g_upThread.joinable()) g_upThread.join();
    if (!g_up.ok) Log(L"Couldn't ask GitHub for a newer version (no internet?). You can install this one.");
    else if (!g_up.newer) Log(L"This is the newest version (" + Widen(g_upMine) + L").");
    else {
        Log(L"Version " + Widen(g_up.version) + L" is out: " + Widen(update::kPage));
        if (!g_busy) ShowUpdate();   // (already installing: only the line)
    }
}

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_COMMAND: {
        const int id = LOWORD(w);
        if (id >= idCard0 && id < idCard0 + kCards) {
            Card& c = g_cards[id - idCard0];
            if (HIWORD(w) == BN_SETFOCUS) { if (GetKeyState(VK_TAB) & 0x8000) ShowCard(c); return 0; }   // (Tab to a card that is scrolled away)
            if (HIWORD(w) != BN_CLICKED && HIWORD(w) != BN_DBLCLK) return 0;
            POINT pt;
            RECT cr;
            GetCursorPos(&pt);
            ScreenToClient(c.h, &pt);
            GetClientRect(c.h, &cr);
            if (Expandable(c) && pt.x >= cr.right - S(40) && pt.x < cr.right && pt.y >= S(24) && pt.y < cr.bottom) {
                const bool was = c.open;   // the arrow: open / close (one card open at a time), the tick stays
                for (Card& o : g_cards) o.open = false;
                c.open = !was;
                Layout();
                ShowCard(c);
                return 0;
            }
            c.on = !c.on;
            InvalidateRect(c.h, nullptr, FALSE);
            return 0;
        }
        switch (id) {
        case idBrowse: {
            BROWSEINFOW bi{};
            bi.hwndOwner = h;
            bi.lpszTitle = L"Pick the MARVEL vs. CAPCOM Fighting Collection folder (the one with MarvelVsCapcomFightingCollection.exe)";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            if (PIDLIST_ABSOLUTE pid = SHBrowseForFolderW(&bi)) {
                wchar_t p[MAX_PATH];
                if (SHGetPathFromIDListW(pid, p)) SetWindowTextW(g_path, p);
                CoTaskMemFree(pid);
            }
            return 0;
        }
        case idInstall: SetBusy(true); Install(); SetBusy(false); return 0;
        case idUninstall: SetBusy(true); Uninstall(); SetBusy(false); return 0;
        case idClose: if (g_downloading) g_cancel = true; else if (!g_busy) DestroyWindow(h); return 0;
        }
        break;
    }
    case WM_DRAWITEM: {
        const auto* d = reinterpret_cast<const DRAWITEMSTRUCT*>(l);
        if (d->CtlID >= idCard0 && d->CtlID < UINT(idCard0 + kCards)) DrawCard(d, g_cards[d->CtlID - idCard0]);
        else DrawButton(d);
        return TRUE;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {   // the folder box and the (read-only) log
        HDC dc = reinterpret_cast<HDC>(w);
        SetTextColor(dc, reinterpret_cast<HWND>(l) == g_log ? kMuted : kText);
        SetBkColor(dc, kEditBg);
        return reinterpret_cast<LRESULT>(g_editBrush);
    }
    case WM_MOUSEWHEEL: return SendMessageW(g_panel, m, w, l);
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: Paint(h); return 0;
    case WM_CLOSE: if (g_downloading) g_cancel = true; if (g_busy) return 0; break;
    case WM_TIMER: SetProgress(g_up.size ? 0.999 * double(g_got.load()) / double(g_up.size) : 0); return 0;
    case kMsgChecked: Checked(); return 0;
    case kMsgDownloaded: Downloaded(); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
HWND Ctl(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, DWORD ex = 0, HWND parent = nullptr) {
    HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), parent ? parent : g_wnd, reinterpret_cast<HMENU>(INT_PTR(id)),
                             GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    return c;
}
HFONT Font(int px, int weight, const wchar_t* face) {
    return CreateFontW(-S(px), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}
}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int show) {
    SetDllDirectoryW(L"");   // no DLLs from the current folder (the ones this program names come from System32 only: /DEPENDENTLOADFLAG, makeinstaller.ps1)
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring mode, folder;
    for (int i = 1; i < argc; i++) {
        std::wstring a = argv[i];
        if ((a == L"/install" || a == L"/uninstall") && i + 1 < argc) { mode = a; folder = argv[++i]; }
        else if (a == L"/shortcutdir" && i + 1 < argc) g_shortcutDir = argv[++i];
        else if (a == L"/folder" && i + 1 < argc) { folder = argv[++i]; }   // (from an older setup that downloaded this one)
        else if (a == L"/uptest" && i + 3 < argc) {   // test: <address of the list> <version to pretend> <where downloads may come from>
            auto n8 = [](const wchar_t* s) { std::string r; while (*s) r += char(*s++); return r; };
            g_upUrl = n8(argv[++i]); g_upMine = n8(argv[++i]); g_upDownloads = n8(argv[++i]);
        }
        else if (a == L"/open" && i + 1 < argc) { const int k = _wtoi(argv[++i]); if (k >= 0 && k < kCards) g_cards[k].open = true; }   // (test: a card opened, for pictures)
        else if (a == L"/maxheight" && i + 1 < argc) g_maxH = _wtoi(argv[++i]);   // (test: as if the screen had only this much height)
        else for (Card& c : g_cards) if (a == c.flag) c.on = c.group == -2;   // (/replace turns its card on, the others' flags turn theirs off)
    }
    g_silent = !mode.empty();
    (void)cmdLine;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SetProcessDPIAware();
    { HDC sdc = GetDC(nullptr); g_dpi = GetDeviceCaps(sdc, LOGPIXELSX); ReleaseDC(nullptr, sdc); }
    g_font = Font(14, FW_NORMAL, L"Segoe UI");
    g_fTitle = Font(40, FW_BLACK, L"Segoe UI Black");
    g_fSub = Font(14, FW_NORMAL, L"Segoe UI");
    g_fCard = Font(15, FW_SEMIBOLD, L"Segoe UI Semibold");
    g_fSmall = Font(12, FW_NORMAL, L"Segoe UI");
    g_fSection = Font(12, FW_BOLD, L"Segoe UI");
    g_bgBrush = CreateSolidBrush(kBg);
    g_editBrush = CreateSolidBrush(kEditBg);
    ScanPayload();
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = g_bgBrush;
    wc.lpszClassName = L"MvC2PartySetup";
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    if (!wc.hIcon) wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    RegisterClassW(&wc);
    const DWORD st = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc{0, 0, S(kW), S(kH)};
    AdjustWindowRect(&rc, st, FALSE);
    g_wnd = CreateWindowW(wc.lpszClassName, L"MvC2 Party Edition - Setup", st, CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left,
                          rc.bottom - rc.top, nullptr, nullptr, inst, nullptr);
    g_path = Ctl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, kPad, kFolderY + 24, kW - 2 * kPad - 110, 28, idPath, WS_EX_CLIENTEDGE);
    g_browse = Ctl(L"BUTTON", L"Browse...", BS_OWNERDRAW | WS_TABSTOP, kW - kPad - 100, kFolderY + 23, 100, 30, idBrowse);
    WNDCLASSW pc{};
    pc.lpfnWndProc = PanelProc;
    pc.hInstance = inst;
    pc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pc.hbrBackground = g_bgBrush;
    pc.lpszClassName = L"MvC2PartySetupCards";
    RegisterClassW(&pc);
    g_panel = Ctl(pc.lpszClassName, L"", WS_CLIPCHILDREN, kPad, kCardsY, kW - kPad, kCardRows * (kCardH + kCardGap), 0, WS_EX_CONTROLPARENT);
    for (int i = 0; i < kCards; i++) {
        const int col = i % 2, row = i / 2;
        g_cards[i].h = Ctl(L"BUTTON", g_cards[i].title, BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP, col * (kCardW + 12), row * (kCardH + kCardGap),
                           kCardW, kCardH, idCard0 + i, 0, g_panel);
    }
    g_log = Ctl(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, kPad, kLogY, kW - 2 * kPad, kLogH, idLog, 0);
    SendMessageW(g_log, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(S(8), S(8)));
    g_install = Ctl(L"BUTTON", L"Install", BS_OWNERDRAW | WS_TABSTOP, kW - kPad - 3 * 120 - 20, kBtnY, 120, 34, idInstall);
    g_uninstall = Ctl(L"BUTTON", L"Uninstall", BS_OWNERDRAW | WS_TABSTOP, kW - kPad - 2 * 120 - 10, kBtnY, 120, 34, idUninstall);
    g_close = Ctl(L"BUTTON", L"Close", BS_OWNERDRAW | WS_TABSTOP, kW - kPad - 120, kBtnY, 120, 34, idClose);
    Layout();
    std::wstring game = !g_silent && !folder.empty() && Exists(folder + L"\\" + kExeName) ? folder : FindGame();
    SetWindowTextW(g_path, game.c_str());
    Log(game.empty() ? L"Couldn't find the game through Steam: press Browse... and pick its folder." : L"Found the game through Steam.");
    { Reader r; if (!r.Open()) Log(L"(No files inside this installer: build it with src\\tools\\makeinstaller.ps1.)"); }
    if (g_silent) {
        SetWindowTextW(g_path, folder.c_str());
        if (mode == L"/install") Install(); else Uninstall();
        int len = GetWindowTextLengthW(g_log);
        std::wstring t(size_t(len) + 1, L'\0');
        GetWindowTextW(g_log, t.data(), len + 1);
        t.resize(size_t(len));
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        int n8 = WideCharToMultiByte(CP_UTF8, 0, t.c_str(), int(t.size()), nullptr, 0, nullptr, nullptr);
        std::string u(size_t(n8), '\0');
        WideCharToMultiByte(CP_UTF8, 0, t.c_str(), int(t.size()), u.data(), n8, nullptr, nullptr);
        if (FILE* lf = _wfopen((std::wstring(tmp) + L"MvC2PartySetup.log").c_str(), L"wb")) { fwrite(u.data(), 1, u.size(), lf); fclose(lf); }
        return g_installFailed ? 1 : 0;
    }
    ShowWindow(g_wnd, show);
    g_upThread = std::thread(CheckForUpdate);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (IsDialogMessageW(g_upWnd ? g_upWnd : g_wnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_cancel = true;
    if (g_upThread.joinable()) g_upThread.detach();   // (closing never waits for the internet)
    ExitProcess(0);
}
