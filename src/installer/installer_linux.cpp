// MvC2 Party Edition installer for Linux / the Steam Deck (2026-12-17). A text menu (Konsole, Desktop Mode) and
// silent --install / --uninstall. Same payload, groups and rules as installer.cpp (read that file's header); the
// payload is the Windows installer's, appended to this program by src\tools\makelinuxinstaller.ps1.
// Built on Windows with Zig as one static x86_64 Linux program (musl): see makelinuxinstaller.ps1.
// Differences from Windows: no desktop shortcut (party_editor.exe is Windows-only; the in-game editor, F11, works),
// the game is found through Steam's Linux library folders (and SD cards under /run/media), and the end tells the
// player to pick Proton Experimental and the Steam launch option WINEDLLOVERRIDES="xinput1_3=n,b;dinput8=n,b" %command% (Steam's config is never edited).
#define MVC2_PORTABLE 1
#define _FILE_OFFSET_BITS 64
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#endif
#ifndef _WIN32
#include <sys/statvfs.h>
#endif
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include <atomic>
#include <functional>
#include <filesystem>
#include <system_error>
#include "unpack.h"
#include "menupatch.h"
#include "thumbinstall.h"
#include "canvas.h"
#include "update.h"
#ifndef _WIN32
#include "x11.h"
#endif

#ifdef _WIN32   // (a test build on Windows with MinGW: the same code, run against a scratch folder)
#include <direct.h>
#include <io.h>
static int MkDir(const char* p) { return _mkdir(p); }
#else
static int MkDir(const char* p) { return mkdir(p, 0755); }
#endif

namespace {
constexpr char kMagic[8] = {'M', 'V', 'C', '2', 'P', 'T', 'Y', '2'};
constexpr char kExeName[] = "MarvelVsCapcomFightingCollection.exe";
constexpr int kAppId = 2634890;
constexpr char kLaunchOption[] = "WINEDLLOVERRIDES=\"xinput1_3=n,b;dinput8=n,b\" %command%";
enum { kCore = 0, kOurStages = 1, kCota = 2, kMenuArc = 3, kMsh = 4, kXvsf = 5, kMshvsf = 6, kMvc = 7, kExamples = 8, kPalettes = 9, kTracks = 10, kMeta = 255 };

struct Opt { int group; const char* title; const char* blurb; const char* flag; bool on; };
Opt g_opts[] = {
    {kOurStages, "Party Edition stages", "Made with AI: these stages and their art were created with the help of Claude Code. Club Hotfoot, Undercity Nine, Tollforge Deep, Glitchlight Arcade, Titan...", "--noours", true},
    {kCota, "Children of the Atom", "The X-Men: COTA stages, rebuilt for MvC2", "--nocota", true},
    {kMsh, "Marvel Super Heroes", "The MSH stages, rebuilt for MvC2", "--nomsh", true},
    {kXvsf, "X-Men vs. Street Fighter", "The XvSF stages, rebuilt for MvC2", "--noxvsf", true},
    {kMshvsf, "MSH vs. Street Fighter", "The Marvel Super Heroes vs. SF stages, rebuilt for MvC2", "--nomshvsf", true},
    {kMvc, "Marvel vs. Capcom", "The MvC stages, rebuilt for MvC2", "--nomvc", true},
    {kExamples, "Example stages", "Small test stages that show stage features (in their own TEST tab)", "--noexamples", true},
    {kPalettes, "Named palettes", "About 30 ready-made colour schemes for every character, picked by name on the select screen", "--nopalettes", true},
    {kTracks, "Extra music tracks", "Original songs that don't belong to a stage", "--notracks", true},
    {-2, "Replace stages I already have", "Your old copies are moved to party_stages/replaced first", "--replace", false},
};
constexpr int kOpts = int(sizeof(g_opts) / sizeof(g_opts[0]));
bool Wanted(int group) {
    for (const Opt& o : g_opts) if (o.group == group) return o.on;
    return true;
}
struct GroupStat { std::set<std::string> stages; uint64_t bytes = 0; int files = 0; std::vector<std::string> names; };
std::map<int, GroupStat> g_stat;
std::string g_built, g_self, g_logText;
bool g_tty = false, g_silent = false, g_gui = false;
std::mutex g_logMutex;              // (the window's install runs on a thread of its own)
std::vector<std::string> g_lines;   // the log, line by line, for the window
std::atomic<int> g_progress{-1};    // 0..1000, -1 = no bar
int g_shotScale = 1;                // --shot-scale (tests)

// ---- text helpers
std::wstring W(const std::string& s) { std::wstring w; if (!rebuild::Utf8ToWide(reinterpret_cast<const uint8_t*>(s.data()), s.size(), w)) for (char c : s) w += wchar_t(uint8_t(c)); return w; }
std::string U(const std::wstring& w) { return rebuild::WideToUtf8(w); }
std::string Lower(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a'); return s; }
const char* C(const char* code) { return g_tty ? code : ""; }   // ANSI colours on a terminal only
#define PINK C("\033[1;95m")
#define BLUE C("\033[1;96m")
#define DIM C("\033[2m")
#define BOLD C("\033[1m")
#define OFF C("\033[0m")
void Log(const std::string& line) {
    std::lock_guard<std::mutex> l(g_logMutex);
    printf("%s\n", line.c_str());
    fflush(stdout);
    g_logText += line + "\n";
    g_lines.push_back(line);
}
std::string Mb(uint64_t b) {
    const double mb = double(b) / (1024.0 * 1024.0);
    char t[32];
    snprintf(t, sizeof(t), mb >= 10 ? "%.0f MB" : "%.1f MB", mb);
    return t;
}

// ---- files (paths: UTF-8 with '/')
std::string Sys(const std::string& rel) { std::string s = rel; for (char& c : s) if (c == '\\') c = '/'; return s; }
bool Exists(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; }
bool IsDir(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }
int64_t FileSize(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode) ? int64_t(st.st_size) : -1; }
bool ReadText(const std::string& p, std::string* out) {
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    out->clear();
    char b[65536];
    size_t n;
    while ((n = fread(b, 1, sizeof(b), f)) > 0) out->append(b, n);
    fclose(f);
    return true;
}
bool WriteText(const std::string& p, const std::string& s) {
    FILE* f = fopen(p.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
    return fclose(f) == 0 && ok;
}
bool MakeDirs(const std::string& dir) {
    if (dir.empty() || IsDir(dir)) return true;
    for (size_t i = 1; i <= dir.size(); i++)
        if (i == dir.size() || dir[i] == '/') {
            const std::string part = dir.substr(0, i);
            if (!IsDir(part) && MkDir(part.c_str()) != 0 && errno != EEXIST) return false;
        }
    return IsDir(dir);
}
std::string DirOf(const std::string& p) { const size_t s = p.find_last_of('/'); return s == std::string::npos ? "." : p.substr(0, s); }
bool CopyFile(const std::string& from, const std::string& to, bool failIfExists) {
    if (failIfExists && Exists(to)) return false;
    FILE* a = fopen(from.c_str(), "rb");
    if (!a) return false;
    const std::string tmp = to + ".copying";
    FILE* b = fopen(tmp.c_str(), "wb");
    if (!b) { fclose(a); return false; }
    char buf[1 << 16];
    size_t n;
    bool ok = true;
    while (ok && (n = fread(buf, 1, sizeof(buf), a)) > 0) ok = fwrite(buf, 1, n, b) == n;
    ok = !ferror(a) && ok;
    fclose(a);
    ok = fclose(b) == 0 && ok;
#ifdef _WIN32
    if (ok) remove(to.c_str());
#endif
    if (!ok || rename(tmp.c_str(), to.c_str()) != 0) { remove(tmp.c_str()); return false; }
    return true;
}
std::vector<std::string> List(const std::string& dir, bool dirs) {
    std::vector<std::string> r;
    DIR* d = opendir(dir.c_str());
    if (!d) return r;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        if (IsDir(dir + "/" + n) == dirs) r.push_back(n);
    }
    closedir(d);
    return r;
}
void RemoveFlatDir(const std::string& dir) {   // a folder that holds only files (our own half-built stage)
    for (const std::string& f : List(dir, false)) remove((dir + "/" + f).c_str());
    rmdir(dir.c_str());
}
std::string Home() { const char* h = getenv("HOME"); return h ? h : ""; }
std::string Real(const std::string& p) {
#ifdef _WIN32
    return p;
#else
    char b[4096];
    return realpath(p.c_str(), b) ? std::string(b) : p;
#endif
}

// ---- finding the game: Steam's Linux library folders (and SD cards), then appmanifest_2634890.acf
std::string VdfValue(const std::string& text, size_t from, const char* key) {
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
std::string FindGame() {
    const std::string home = Home();
    std::vector<std::string> roots;
    if (const char* e = getenv("MVC2_STEAM_ROOT")) roots.push_back(e);   // (tests: a scratch Steam folder)
    if (!home.empty())
        for (const char* r : {"/.local/share/Steam", "/.steam/steam", "/.steam/root", "/.steam/debian-installation",
                              "/.var/app/com.valvesoftware.Steam/.local/share/Steam", "/.var/app/com.valvesoftware.Steam/data/Steam"})
            roots.push_back(home + r);
    std::vector<std::string> libs = roots;
    for (const std::string& steam : roots)
        for (const char* v : {"/steamapps/libraryfolders.vdf", "/config/libraryfolders.vdf"}) {
            std::string vdf;
            if (!ReadText(steam + v, &vdf)) continue;
            for (size_t p = vdf.find("\"path\""); p != std::string::npos; p = vdf.find("\"path\"", p + 6)) {
                const std::string s = VdfValue(vdf, p, "path");
                if (!s.empty()) libs.push_back(s);
            }
        }
    if (!getenv("MVC2_STEAM_ROOT"))   // SD cards and other drives: /run/media/<user>/<card>, /run/media/<card>, /media/...
        for (const char* base : {"/run/media", "/media", "/mnt"})
            for (const std::string& a : List(base, true)) {
                const std::string pa = std::string(base) + "/" + a;
                std::vector<std::string> mounts{pa};
                for (const std::string& b : List(pa, true)) mounts.push_back(pa + "/" + b);
                for (const std::string& m : mounts) { libs.push_back(m); libs.push_back(m + "/SteamLibrary"); }
            }
    std::set<std::string> seen;
    for (const std::string& lib : libs) {
        if (!seen.insert(Real(lib)).second) continue;
        std::string acf;
        if (!ReadText(lib + "/steamapps/appmanifest_" + std::to_string(kAppId) + ".acf", &acf)) continue;
        const std::string dir = VdfValue(acf, 0, "installdir");
        const std::string game = lib + "/steamapps/common/" + dir;
        if (!dir.empty() && Exists(game + "/" + kExeName)) return game;
    }
    return "";
}
// The game (under Proton) or the Windows editor running: /proc/<pid>/cmdline names the .exe.
bool GameRunning() {
    const std::string me = std::to_string(getpid());
    for (const std::string& pid : List("/proc", true)) {
        if (pid.empty() || pid[0] < '0' || pid[0] > '9' || pid == me) continue;
        std::string cmd;
        if (!ReadText("/proc/" + pid + "/cmdline", &cmd)) continue;
        cmd = Lower(cmd);
        if (cmd.find("marvelvscapcomfightingcollection.exe") != std::string::npos || cmd.find("party_editor.exe") != std::string::npos) return true;
    }
    return false;
}

// ---- the payload (at the end of this program)
struct Reader {
    FILE* f = nullptr;
    int64_t end = 0;
    bool Open() {
        f = fopen(g_self.c_str(), "rb");
        if (!f) return false;
        if (fseeko(f, 0, SEEK_END) != 0) return false;
        const int64_t sz = int64_t(ftello(f));
        char t[16];
        if (sz < 16 || fseeko(f, off_t(sz - 16), SEEK_SET) != 0 || fread(t, 1, 16, f) != 16 || memcmp(t, kMagic, 8) != 0) return false;
        uint64_t off;
        memcpy(&off, t + 8, 8);
        end = sz - 16;
        return int64_t(off) <= end && fseeko(f, off_t(off), SEEK_SET) == 0;
    }
    bool Read(void* p, size_t n) { return n == 0 || fread(p, 1, n, f) == n; }
    int64_t Pos() { return int64_t(ftello(f)); }
    void Skip(uint64_t n) { fseeko(f, off_t(n), SEEK_CUR); }
    struct Rec { uint8_t grp = 0, codec = 0; std::string path; uint64_t size = 0, full = 0; uint32_t crc = 0; };
    bool Next(Rec& q) {
        uint16_t n;
        if (!Read(&q.grp, 1) || !Read(&n, 2)) return false;
        q.path.assign(n, '\0');
        return Read(&q.path[0], n) && Read(&q.size, 8) && Read(&q.codec, 1) && Read(&q.full, 8) && Read(&q.crc, 4) && int64_t(q.size) <= end - Pos();
    }
    bool Data(const Rec& q, rebuild::Bytes& out) {
        rebuild::Bytes b(size_t(q.size));
        return Read(b.data(), b.size()) && unpack::ToBytes(q.codec, b.data(), b.size(), size_t(q.full), q.crc, out);
    }
    ~Reader() { if (f) fclose(f); }
};
// Unpacks and writes the files on several threads (pictures take the time). At most ~96 MB of packed data waits.
class Workers {
    struct Job { uint8_t codec; uint64_t full; uint32_t crc; rebuild::Bytes data; std::string path, rel; };
    std::deque<Job> jobs_;
    std::vector<std::thread> threads_;
    std::mutex m_;
    std::condition_variable more_, room_;
    size_t waiting_ = 0;
    bool done_ = false;
    void Run() {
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
                if (j.codec == 3 || j.codec == 4) ok = unpack::PictureToFile(nullptr, j.codec, j.data.data(), j.data.size(), j.crc, W(j.path));
                else {
                    rebuild::Bytes out;
                    ok = unpack::ToBytes(j.codec, j.data.data(), j.data.size(), size_t(j.full), j.crc, out) && rebuild::WriteFileAll(W(j.path), out.data(), out.size());
                }
            } catch (const std::bad_alloc&) {}
            std::lock_guard<std::mutex> l(m_);
            waiting_ -= j.data.size();
            if (ok) written++; else failed.push_back(j.rel);
            room_.notify_all();
        }
    }
public:
    int written = 0;
    std::vector<std::string> failed;
    void Add(const Reader::Rec& q, rebuild::Bytes&& data, const std::string& path, const std::string& rel) {
        if (threads_.empty()) {
            rebuild::Crc32(nullptr, 0);
            png::Crc(0, nullptr, 0);   // (the tables, before the threads need them)
            const unsigned n = std::thread::hardware_concurrency();
            for (unsigned i = 0; i < (n < 2 ? 2u : n > 8 ? 8u : n); i++) threads_.emplace_back([this] { Run(); });
        }
        std::unique_lock<std::mutex> l(m_);
        room_.wait(l, [&] { return waiting_ <= (96u << 20); });
        waiting_ += data.size();
        jobs_.push_back({q.codec, q.full, q.crc, std::move(data), path, rel});
        more_.notify_one();
    }
    void Finish() {
        {
            std::unique_lock<std::mutex> l(m_);
            room_.wait(l, [&] { return waiting_ == 0; });
            done_ = true;
        }
        more_.notify_all();
        for (auto& t : threads_) t.join();
        threads_.clear();
    }
    ~Workers() { Finish(); }
};

bool IsRecipe(const std::string& rel) { return rel.size() > 7 && rel.compare(rel.size() - 7, 7, ".recipe") == 0; }
std::string StageOf(const std::string& rel) {   // payload path "party_stages\custom\<id>\file" or "...\<id>.recipe" -> <id>
    const std::string pre = "party_stages\\custom\\";
    if (rel.compare(0, pre.size(), pre) != 0) return "";
    size_t s = rel.find('\\', pre.size());
    if (s == std::string::npos && IsRecipe(rel)) s = rel.size() - 7;
    return s == std::string::npos ? "" : rel.substr(pre.size(), s - pre.size());
}
bool ScanPayload() {
    Reader r;
    if (!r.Open()) return false;
    Reader::Rec q;
    rebuild::Bytes v;
    while (r.Pos() < r.end) {
        if (!r.Next(q)) return false;
        const std::string& p8 = q.path;
        if (q.grp == kMeta) {
            if (!r.Data(q, v)) return false;
            if (p8 == "built") g_built.assign(v.begin(), v.end());
            continue;
        }
        GroupStat& s = g_stat[q.grp];
        const std::string st = StageOf(p8);
        if (!st.empty() && IsRecipe(p8) && q.grp != kCore) {   // an arcade stage's recipe (2026-12-18): its name and size are in its header
            if (!r.Data(q, v)) return false;
            std::string name;
            uint64_t disk = 0;
            if (rebuild::RecipeInfo(v, name, disk)) { s.bytes += disk; s.names.push_back(name); }
            else s.bytes += q.full;
            s.files++;
            s.stages.insert(st);
            continue;
        }
        s.bytes += q.full;
        if (q.grp == kTracks && p8 == "party_music\\tracks.txt") {   // "id|gain|name" lines: the songs' names
            if (!r.Data(q, v)) return false;
            for (const std::string& n : rebuild::TrackNames(v)) s.names.push_back(n);
            continue;
        }
        s.files++;
        if (!st.empty()) s.stages.insert(st);
        if (!st.empty() && q.full < (1u << 20) && p8.size() > 11 && p8.compare(p8.size() - 11, 11, "\\stage.json") == 0) {
            if (!r.Data(q, v)) return false;
            const std::string j(v.begin(), v.end());
            size_t k = j.find("\"name\"");
            if (k != std::string::npos && (k = j.find('"', j.find(':', k) + 1)) != std::string::npos) {
                const size_t e = j.find('"', k + 1);
                if (e != std::string::npos) s.names.push_back(j.substr(k + 1, e - k - 1));
            }
            continue;
        }
        r.Skip(q.size);
    }
    return true;
}

// party_music/tracks.txt: add the payload's lines whose track id ("id|gain|name") the player's file doesn't have.
void MergeTracks(const std::string& dst, const std::string& add) {
    std::string have;
    ReadText(dst, &have);
    std::set<std::string> ids;
    auto idOf = [](const std::string& line) { return line.substr(0, line.find('|')); };
    auto lines = [](const std::string& t, auto fn) {
        size_t a = 0;
        while (a < t.size()) {
            size_t e = t.find('\n', a);
            std::string l = t.substr(a, e == std::string::npos ? std::string::npos : e - a);
            while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
            if (!l.empty()) fn(l);
            if (e == std::string::npos) break;
            a = e + 1;
        }
    };
    lines(have, [&](const std::string& l) { ids.insert(idOf(l)); });
    std::string out = have;
    if (!out.empty() && out.back() != '\n') out += "\r\n";
    int added = 0;
    lines(add, [&](const std::string& l) { if (!ids.count(idOf(l))) { out += l + "\r\n"; added++; ids.insert(idOf(l)); } });
    if (!added) return;
    MakeDirs(DirOf(dst));
    WriteText(dst, out);
    Log("  added " + std::to_string(added) + " music track(s) to the music list");
}

std::string Today() {
    const time_t t = time(nullptr);
    char d[16];
    strftime(d, sizeof(d), "%Y-%m-%d", localtime(&t));
    return d;
}
std::string Trim(std::string s) {
    while (!s.empty() && (s.back() == '/' || s.back() == ' ' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    while (!s.empty() && s[0] == ' ') s.erase(0, 1);
    if (s.size() >= 2 && (s[0] == '"' || s[0] == '\'') && s.back() == s[0]) s = s.substr(1, s.size() - 2);
    if (s.size() >= 2 && s[0] == '~' && s[1] == '/') s = Home() + s.substr(1);
    return s;
}
uint64_t WantedBytes() {
    uint64_t b = 0;
    for (auto& [g, s] : g_stat) if (g == kCore || g == kMenuArc || Wanted(g)) b += s.bytes;
    return b;
}
int64_t FreeBytes(const std::string& dir) {
#ifdef _WIN32
    (void)dir;
    return -1;
#else
    struct statvfs v;
    return statvfs(dir.c_str(), &v) == 0 ? int64_t(v.f_bavail) * int64_t(v.f_frsize) : -1;
#endif
}

void Progress(double p) {
    g_progress = int(p * 1000);
    if (g_gui) return;
    static int last = -1;
    const int pc = int(p * 100);
    if (pc == last) return;
    last = pc;
    if (g_tty) {   // a bar in the terminal too: [##########----------]  50%
        std::string bar(30, '-');
        for (int i = 0; i < pc * 30 / 100; i++) bar[size_t(i)] = '#';
        printf("\r  %s[%s]%s %3d%%", PINK, bar.c_str(), OFF, pc);
        fflush(stdout);
        if (pc >= 100) printf("\n");
    }
    else if (pc % 10 == 0) { printf("  %d%%\n", pc); fflush(stdout); }
}

bool Install(const std::string& game) {
    if (!Exists(game + "/" + kExeName)) { Log("That folder has no " + std::string(kExeName) + ". Pick the Fighting Collection's folder."); return false; }
    if (GameRunning()) { Log("Close the game first (and the Party Editor, if it runs), then install again."); return false; }
    Reader r;
    if (!r.Open()) { Log("This installer is damaged (no files inside). Download it again."); return false; }
    const int64_t first = r.Pos();
    // Stage folders that are there before we start are the player's: never written into (names compared without case, as on Windows).
    std::map<std::string, std::string> had;   // lower-case id -> the folder's own name
    std::set<std::string> kept;
    int replaced = 0;
    const std::string today = Today();
    for (const std::string& d : List(game + "/party_stages/custom", true)) if (d[0] != '.') had[Lower(d)] = d;
    if (!Exists(game + "/party_editor.exe"))   // first install over a vanilla game: its own dinput8 / xinput1_3 (if any) kept as .orig
        for (const char* dll : {"dinput8.dll", "xinput1_3.dll"}) {
            const std::string p = game + "/" + dll;
            if (Exists(p) && !Exists(p + ".orig")) rename(p.c_str(), (p + ".orig").c_str());
        }
    int files = 0, stagesNew = 0;
    std::set<std::string> newStages;
    Workers work;
    rebuild::Source source;
    int rebuilt = 0, recipesFailed = 0, hiddenBuiltin = 0;
    std::vector<std::string> thumbStages;   // rebuilt stages: their selector pictures are drawn at the end (thumbinstall.h)
    Log("Installing into " + game + " ...");
    Progress(0);
    while (r.Pos() < r.end) {
        Progress(double(r.Pos() - first) / double(r.end - first));
        Reader::Rec q;
        if (!r.Next(q)) { Log("This installer is damaged. Download it again."); return false; }
        const int grp = q.grp;
        const uint64_t size = q.full;
        const std::string rel = q.path;   // (backslashes, as in the payload)
        bool want = true;
        if (grp == kMeta) {
            rebuild::Bytes v;
            if (!r.Data(q, v)) { Log("This installer is damaged. Download it again."); return false; }
            continue;
        }
        if (rel.find("..") != std::string::npos || rel.find(':') != std::string::npos || rel.empty() || rel[0] == '\\' || rel[0] == '/') want = false;
        if (grp != kCore && grp != kMenuArc && !Wanted(grp)) want = false;
        if (grp == kMenuArc) {   // (2026-12-19) the 8-tile Select Game menu: a patch applied to the player's own menu.arc (menupatch.h)
            rebuild::Bytes patch;
            if (!r.Data(q, patch)) { Log("This installer is damaged. Download it again."); return false; }
            if (want) {
                std::string why;
                const int k = menupatch::Install(W(game) + L"\\nativeDX11x64\\arc\\pc\\menu.arc", patch, why);
                if (k == 2) Log("  Select Game menu: the Party Edition tile is updated.");
                else if (k > 0) Log("  Select Game menu: the Party Edition tile is in (your own menu.arc is kept as menu.arc.orig).");
                else Log("  " + why + (k == 0 ? ": the 8-tile menu is skipped (Party Edition is still on the list)." : ""));
            }
            continue;
        }
        const std::string stage = StageOf(rel), stageKey = Lower(stage);
        rebuild::Bytes blob;
        rebuild::Recipe recipe;
        const bool isRecipe = !stage.empty() && IsRecipe(rel);
        if (isRecipe) {
            if (!r.Data(q, blob)) { Log("This installer is damaged. Download it again."); return false; }
            q.size = 0;
            if (want && (!had.count(stageKey) || Wanted(-2))) {
                if (!source.tried) Log("  rebuilding stages from your game's own files ...");
                std::wstring why;
                rebuild::Open(blob, source, W(game), recipe, why);
                if (!why.empty()) { Log("  skipped \"" + stage + "\": " + U(why)); recipesFailed++; want = false; }
            }
        }
        std::string movedTo;
        if (want && !stage.empty() && had.count(stageKey)) {
            const std::string theirs = had[stageKey];
            if (Wanted(-2)) {   // replace: the player's copy moves to party_stages/replaced/<date>/<id> (then <id>-2, -3 ...)
                const std::string bdir = game + "/party_stages/replaced/" + today;
                MakeDirs(bdir);
                std::string to = bdir + "/" + theirs;
                for (int k = 2; Exists(to); k++) to = bdir + "/" + theirs + "-" + std::to_string(k);
                if (rename((game + "/party_stages/custom/" + theirs).c_str(), to.c_str()) == 0) { had.erase(stageKey); replaced++; movedTo = to; }
                else { want = false; if (kept.insert(stageKey).second) Log("  couldn't move your \"" + theirs + "\" aside: kept, not replaced"); }
            } else { want = false; if (kept.insert(stageKey).second) Log("  kept your own \"" + theirs + "\" (not replaced)"); }
        }
        const std::string dst = game + "/" + Sys(rel);
        if (want && Lower(rel) == "party_music\\tracks.txt") {   // merged, never replaced
            rebuild::Bytes add;
            if (!r.Data(q, add)) { Log("This installer is damaged. Download it again."); return false; }
            MergeTracks(dst, std::string(add.begin(), add.end()));
            continue;
        }
        if (want && Lower(rel).compare(0, 12, "party_music\\") == 0 && Exists(dst)) want = false;   // the player's music stays
        if (want && grp == kPalettes && Exists(dst)) want = false;   // named palettes: only added, never overwritten
        if (!want) { r.Skip(q.size); continue; }
        if (isRecipe) {   // into a folder of its own first, so a half-built stage never gets the real name
            const std::string dir = game + "/party_stages/custom/" + stage, tmp = game + "/party_stages/rebuilding-" + stage;
            RemoveFlatDir(tmp);
            MakeDirs(DirOf(dir));
            std::wstring why = L"couldn't make its folder";
            int n = MakeDirs(tmp) ? rebuild::Build(recipe, W(tmp), why) : -1;
            if (n >= 0 && rename(tmp.c_str(), dir.c_str()) != 0) { n = -1; why = L"couldn't move it into place"; }
            if (n >= 0) { files += n; rebuilt++; thumbStages.push_back(stage); if (newStages.insert(stageKey).second) stagesNew++; if (rebuild::HideReplacedBuiltin(W(game), W(stage)) >= 0) hiddenBuiltin++; }
            else {
                RemoveFlatDir(tmp);
                recipesFailed++;
                Log("  couldn't rebuild \"" + stage + "\": " + U(why));
                if (!movedTo.empty() && rename(movedTo.c_str(), dir.c_str()) == 0) { replaced--; Log("  (your own copy is back in its place)"); }
            }
            continue;
        }
        MakeDirs(DirOf(dst));
        rebuild::Bytes data(size_t(q.size));
        if (!r.Read(data.data(), data.size())) { Log("Read error."); return false; }
        work.Add(q, std::move(data), dst, rel);
        if (!stage.empty() && newStages.insert(stageKey).second) stagesNew++;
    }
    work.Finish();
    files += work.written;
    Progress(1);
    for (const std::string& x : work.failed) Log("  couldn't write " + Sys(x));
    if (!thumbStages.empty()) {   // the selector's pictures of the rebuilt stages, drawn here (the installer carries none)
        Log("  drawing the stage selector's pictures ...");
        int pics = 0, picsFailed = 0;
        for (const std::string& s : thumbStages) {
            std::string why;
            const int k = thumbinstall::Make(W(game), W(s), why);
            files += k;
            pics += k;
            if (!why.empty()) { picsFailed++; Log("  no selector picture for \"" + s + "\": " + why); }
        }
        Log("Drew " + std::to_string(pics) + " stage selector pictures" + (picsFailed ? " (" + std::to_string(picsFailed) + " stages without one)." : "."));
    }
    if (!work.failed.empty()) Log("NOTE: " + std::to_string(work.failed.size()) + " files are missing (disk full, or a damaged download?). Run the installer again with \"Replace stages I already have\" on.");
    if (rebuilt) Log("Rebuilt " + std::to_string(rebuilt) + " stages from your game's own files.");
    if (hiddenBuiltin) Log("The rebuilt MvC2 stages are on the stage selector's MVC2 tab in place of the game's own " + std::to_string(hiddenBuiltin) + ".");
    if (recipesFailed) Log("NOTE: " + std::to_string(recipesFailed) + " stages couldn't be built from your game's own files (see above) and were left out; the rest of the mod works.");
    if (replaced) Log("Replaced " + std::to_string(replaced) + " stages you had: your old copies are in party_stages/replaced/" + today + ".");
    Log("Done: " + std::to_string(files) + " files, " + std::to_string(stagesNew) + " stages added.");
    Log("");
    Log("TWO MORE STEPS in Steam: right-click MARVEL vs. CAPCOM Fighting Collection > Properties, then:");
    Log("1. Compatibility: tick \"Force the use of a specific Steam Play compatibility tool\" and pick Proton Experimental.");
    Log("2. General > Launch Options: enter");
    Log(std::string("    ") + kLaunchOption);
    Log("(Type it exactly as shown, quotes included. It makes Proton load the mod.)");
    Log("Then start the game and pick \"Party Edition\" on the Select Game screen.");
    Log("Editing: the in-game editor (F11) works on the Deck. The offline Party Editor (party_editor.exe) is Windows-only.");
    return work.failed.empty();
}

// Deletes a file or a whole folder. Each folder is read to the end before anything in it is deleted: on the Deck's
// NTFS SD card (ntfs3) deleting while reading a folder skipped entries, so std::filesystem::remove_all left folders
// behind ("Directory not empty", 2026-12-17). A folder that still isn't empty is read and emptied again (3 tries).
// Never follows a link (it's removed itself). Returns the count removed; false in *ok on anything left.
uintmax_t RemoveTree(const std::string& p, bool* ok) {
#ifdef _WIN32
    std::error_code ec;
    const uintmax_t k = std::filesystem::remove_all(std::filesystem::u8path(p), ec);
    if (ec) *ok = false;
    return ec ? 0 : k;
#else
    struct stat st;
    if (lstat(p.c_str(), &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) { if (unlink(p.c_str()) == 0) return 1; *ok = false; return 0; }
    uintmax_t n = 0;
    for (int pass = 0; pass < 3; pass++) {
        std::vector<std::string> names;
        if (DIR* d = opendir(p.c_str())) {
            while (dirent* e = readdir(d)) if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) names.push_back(e->d_name);
            closedir(d);
        }
        for (const std::string& nm : names) n += RemoveTree(p + "/" + nm, ok);
        if (rmdir(p.c_str()) == 0) return n + 1;
        if (errno != ENOTEMPTY && errno != EEXIST) break;
    }
    *ok = false;
    return n;
#endif
}

bool Uninstall(const std::string& game) {
    if (!Exists(game + "/" + kExeName)) { Log("That folder has no " + std::string(kExeName) + "."); return false; }
    if (GameRunning()) { Log("Close the game first."); return false; }
    // Everything the mod adds goes (TheSplitScreenGuy 2026-12-17: "the uninstall should get rid of everything"): the DLLs and
    // padprobe, and every entry at the top of the game folder whose name starts with "party" (party_stages, party_music,
    // party_palettes, party_editor, party_cache, party_monitor, party.ini and its .bak copies, party_presets.json,
    // party_lights.json, ...), the player's own stages / skins / settings included, plus logs\ when it holds party.log.
    uintmax_t n = 0;
    bool failed = false;
    for (const char* fl : {"xinput1_3.dll", "dinput8.dll", "padprobe.exe"}) {
        if (!Exists(game + "/" + fl)) continue;
        if (!menupatch::OurFile(W(game) + L"\\" + W(fl))) { Log("  " + std::string(fl) + " isn't this mod's file: left where it is."); continue; }
        if (remove((game + "/" + fl).c_str()) == 0) n++; else { failed = true; Log("  couldn't remove " + std::string(fl)); }
    }
    std::vector<std::string> names;
    if (DIR* d = opendir(game.c_str())) {
        while (dirent* e = readdir(d)) if (Lower(e->d_name).compare(0, 5, "party") == 0) names.push_back(e->d_name);
        closedir(d);
    }
    if (Exists(game + "/logs/party.log") || Exists(game + "/logs/early.log")) names.push_back("logs");   // (the mod's logs)
    for (const std::string& name : names) {
        bool ok = true;
        n += RemoveTree(game + "/" + name, &ok);
        if (!ok) { failed = true; Log("  couldn't remove all of " + name + " (is a file in it open?)"); }
    }
    for (const char* dll : {"dinput8.dll", "xinput1_3.dll"}) {
        const std::string p = game + "/" + dll;
        if (Exists(p + ".orig") && !Exists(p)) rename((p + ".orig").c_str(), p.c_str());
    }
    const std::string arc = game + "/nativeDX11x64/arc/pc/menu.arc";
    if (Exists(arc + ".orig") && !menupatch::OurMenu(W(game) + L"\\nativeDX11x64\\arc\\pc\\menu.arc")) { remove((arc + ".orig").c_str()); Log("The game's menu.arc is already its own (updated by Steam?): left as it is."); }
    else if (Exists(arc + ".orig") && CopyFile(arc + ".orig", arc, false)) { remove((arc + ".orig").c_str()); Log("Restored the game's own menu.arc."); }
    Log("Removed " + std::to_string(n) + " files and folders: the mod and all its stages, music, skins and settings." + (failed ? " Some couldn't be removed (see above)." : ""));
    Log("You can now clear the Steam launch option (" + std::string(kLaunchOption) + ") if nothing else needs it.");
    return true;
}

void WriteLogFile() {
    const char* t = getenv("TMPDIR");
    const std::string p = std::string(t && *t ? t : "/tmp") + "/MvC2PartySetup.log";
    std::lock_guard<std::mutex> l(g_logMutex);
    WriteText(p, g_logText);
}

// ---- Updates (TheSplitScreenGuy 2026-12-29, as installer.cpp): asks GitHub for the releases with the system's curl (this program has no
// TLS of its own). A newer one is offered with its notes; the new setup is saved next to this one, checked against GitHub's
// SHA-256 and started. No curl or no internet: one line in the log, nothing else.
update::Info g_up;
std::string g_upUrl = update::kReleases, g_upMine = PARTY_VERSION, g_upDownloads = update::kDownloads;   // (--uptest: a test server)
std::atomic<bool> g_cancel{false};
// Runs curl with these arguments (no shell); its output goes into out, or (outFile) curl writes the file itself. false = failed.
bool Curl(std::vector<std::string> args, std::string* out, const std::string& outFile = "", uint64_t full = 0) {
    args.insert(args.begin(), {"curl", "-fsSL", "-A", "MvC2PartySetup", "--connect-timeout", "8"});
#ifdef _WIN32
    (void)outFile; (void)full;   // (test build: the check only)
    std::string cmd;
    for (const std::string& a : args) cmd += "\"" + a + "\" ";
    FILE* p = _popen(("\"" + cmd + "\"").c_str(), "rb");
    if (!p) return false;
    char b[4096];
    for (size_t n; out && (n = fread(b, 1, sizeof(b), p)) > 0;) out->append(b, n);
    return _pclose(p) == 0;
#else
    int fd[2] = {-1, -1};
    if (out && pipe(fd) != 0) return false;
    const pid_t pid = fork();
    if (pid < 0) { if (out) { close(fd[0]); close(fd[1]); } return false; }
    if (pid == 0) {
        if (out) { dup2(fd[1], 1); close(fd[0]); close(fd[1]); }
        const int null = open("/dev/null", O_RDWR);
        if (null >= 0) { dup2(null, 2); dup2(null, 0); }
        std::vector<char*> v;
        for (std::string& a : args) v.push_back(a.data());
        v.push_back(nullptr);
        unsetenv("LD_LIBRARY_PATH");   // (started from Steam: its own libraries don't fit the system's curl)
        unsetenv("LD_PRELOAD");
        execvp("curl", v.data());
        _exit(127);
    }
    if (out) {
        close(fd[1]);
        char b[4096];
        for (ssize_t n; (n = read(fd[0], b, sizeof(b))) > 0;) if (out->size() < (8u << 20)) out->append(b, size_t(n));
        close(fd[0]);
    }
    for (;;) {
        int st = 0;
        const pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) return WIFEXITED(st) && WEXITSTATUS(st) == 0;
        if (r < 0) return false;
        if (g_cancel) { kill(pid, SIGTERM); waitpid(pid, &st, 0); return false; }
        if (full) Progress(0.97 * double(std::max<int64_t>(0, FileSize(outFile))) / double(full));
        usleep(100000);
    }
#endif
}
void CheckForUpdate() {
    std::string body;
    if (Curl({"--max-time", "20", g_upUrl}, &body)) g_up = update::Read(body, g_upMine, false, uint64_t(FileSize(g_self)), g_upDownloads);
}
void LogUpdate() {
    if (!g_up.ok) Log("Couldn't ask GitHub for a newer version (no internet?). You can install this one.");
    else if (!g_up.newer) Log("This is the newest version (" + g_upMine + ").");
    else Log("Version " + g_up.version + " is out: " + std::string(update::kPage));
}
// Downloads the new setup and returns its path ("" = failed, the log says why).
std::string DownloadUpdate() {
    if (g_up.sha256.empty()) { Log("GitHub lists no checksum for the new version, so it isn't downloaded from here. Get it from " + std::string(update::kPage) + "."); return ""; }
    std::string dir = DirOf(g_self);
    if (access(dir.c_str(), W_OK) != 0) dir = Home();
    const std::string to = dir + "/MvC2PartySetup-SteamDeck-" + g_up.version, part = to + ".part";
    const int64_t free = FreeBytes(dir);
    if (free >= 0 && uint64_t(free) < g_up.size + (64ull << 20)) { Log("Not enough space for the download: it needs " + Mb(g_up.size) + ", " + dir + " has " + Mb(uint64_t(free)) + " free."); return ""; }
    Log("Downloading version " + g_up.version + " (" + Mb(g_up.size) + ") to " + to);
    remove(part.c_str());
    bool ok = false;
    for (int i = 0; i < 5 && !ok && !g_cancel; i++) {   // (a dropped connection goes on where it stopped)
        ok = Curl({"--speed-limit", "1000", "--speed-time", "30", "-C", "-", "-o", part, g_up.url}, nullptr, part, g_up.size);
        if (!ok && !g_cancel) usleep(2000000);
    }
    auto fail = [&](const std::string& why) { remove(part.c_str()); Log(why); return std::string(); };
    if (g_cancel) return fail("Download cancelled.");
    if (!ok || uint64_t(FileSize(part)) != g_up.size) return fail("The download stopped. Try again, or get it from " + std::string(update::kPage) + ".");
    {
        update::Sha256 sha;
        FILE* f = fopen(part.c_str(), "rb");
        if (!f) return fail("The downloaded file can't be read.");
        std::vector<char> b(1 << 20);
        for (size_t n; (n = fread(b.data(), 1, b.size(), f)) > 0;) sha.Add(b.data(), n);
        fclose(f);
        if (sha.Hex() != g_up.sha256) return fail("The downloaded file isn't the one on GitHub, so it was thrown away. Try again.");
    }
    chmod(part.c_str(), 0755);
    if (rename(part.c_str(), to.c_str()) != 0) return fail("The new setup couldn't be saved as " + to + ".");
    Progress(1);
    return to;
}
// This program becomes the new setup, with the same game folder and options. Only returns if that failed.
void StartSetup(const std::string& file, const std::string& game, bool text) {
#ifndef _WIN32
    std::vector<std::string> a{file};
    if (text) a.push_back("--text");
    if (Exists(game + "/" + kExeName)) { a.push_back("--folder"); a.push_back(game); }
    for (const Opt& o : g_opts) if (o.on == (o.group == -2)) a.push_back(o.flag);
    std::vector<char*> v;
    for (std::string& s : a) v.push_back(s.data());
    v.push_back(nullptr);
    execv(file.c_str(), v.data());
#else
    (void)game; (void)text;
#endif
    Log("Downloaded. Start it yourself: " + file);
}

// ---- the text menu
std::string Ask(const std::string& prompt) {
    printf("%s", prompt.c_str());
    fflush(stdout);
    std::string s;
    if (!std::getline(std::cin, s)) return "\x04";   // end of input: quit
    while (!s.empty() && (s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}
void ShowMenu(const std::string& game, bool found) {
    printf("\n%s  MvC2 PARTY EDITION %s %s- Setup for Steam Deck / Linux%s", PINK, OFF, BLUE, OFF);
    if (!g_built.empty()) printf("   %s(version %s, build %s)%s", DIM, PARTY_VERSION, g_built.c_str(), OFF);
    printf("\n  %sDeveloped by Claude Code - Directed by TheSplitScreenGuy%s\n\n", DIM, OFF);
    printf("%s  GAME FOLDER%s\n  %s\n", BLUE, OFF, game.empty() ? "(not found: press F and type it)" : game.c_str());
    if (!game.empty()) printf("  %s%s%s\n", DIM, found ? "(found through Steam)" : "(typed in)", OFF);
    printf("\n%s  CHOOSE WHAT TO INSTALL%s  %sThe mod, the editor and the rebuilt MvC2 stages are always installed.%s\n", BLUE, OFF, DIM, OFF);
    for (int i = 0; i < kOpts; i++) {
        const Opt& o = g_opts[i];
        std::string meta;
        if (o.group >= 0) {
            auto it = g_stat.find(o.group);
            const size_t n = it == g_stat.end() ? 0 : it->second.stages.size();
            const uint64_t b = it == g_stat.end() ? 0 : it->second.bytes;
            meta = o.group == kPalettes ? std::to_string(it == g_stat.end() ? 0 : it->second.files) + " palettes, " + Mb(b)
                 : o.group == kTracks ? std::to_string(it == g_stat.end() ? 0 : it->second.files) + " songs, " + Mb(b)
                                        : std::to_string(n) + (n == 1 ? " stage, " : " stages, ") + Mb(b);
        }
        printf("  %s%d%s %s %-32s %s%s%s\n", BOLD, i + 1, OFF, o.on ? (g_tty ? "\033[1;95m[x]\033[0m" : "[x]") : "[ ]", o.title, DIM, meta.c_str(), OFF);
    }
    printf("\n  %s1-%d%s switch an option on/off   %sL<n>%s list what's in it (e.g. L2)\n", BOLD, kOpts, OFF, BOLD, OFF);
    printf("  %sI%s Install   %sU%s Uninstall   %sF%s change the game folder   %sQ%s quit\n", BOLD, OFF, BOLD, OFF, BOLD, OFF, BOLD, OFF);
}
void WaitEnter() { if (g_tty) Ask("\nPress Enter to close."); }

int Menu(const std::string& given) {
    std::string game = given.empty() ? FindGame() : given;
    bool found = !game.empty() && given.empty();
    CheckForUpdate();
    LogUpdate();
    if (g_up.newer) {
        printf("\n%s  Version %s is out%s (this is the setup of version %s). What's new:\n\n%s\n\n", BLUE, g_up.version.c_str(), OFF, g_upMine.c_str(), g_up.notes.c_str());
        if (Lower(Ask("  Download it (" + Mb(g_up.size) + ")? (y/N) ")) == "y") {
            const std::string f = DownloadUpdate();
            if (!f.empty()) StartSetup(f, game, true);
        }
    }
    for (;;) {
        ShowMenu(game, found);
        std::string a = Ask("\n> ");
        if (a == "\x04") return 0;
        std::string k = Lower(a);
        if (k.empty()) continue;
        if (k == "q") return 0;
        if (k == "f") {
            const std::string g = Trim(Ask("Game folder (the one with " + std::string(kExeName) + "): "));
            if (g == "\x04") return 0;
            if (!g.empty()) { game = g; found = false; if (!Exists(game + "/" + kExeName)) printf("  (no %s in that folder)\n", kExeName); }
            continue;
        }
        if (k[0] == 'l' && k.size() > 1) {
            const int i = atoi(k.c_str() + 1) - 1;
            if (i >= 0 && i < kOpts) {
                printf("\n  %s%s%s: %s\n", BOLD, g_opts[i].title, OFF, g_opts[i].blurb);
                auto it = g_stat.find(g_opts[i].group);
                if (it != g_stat.end() && !it->second.names.empty()) {
                    std::string s;
                    for (size_t j = 0; j < it->second.names.size(); j++) s += (j ? ", " : "") + it->second.names[j];
                    printf("  %s\n", s.c_str());
                }
                Ask("  (Enter) ");
            }
            continue;
        }
        if (k[0] >= '0' && k[0] <= '9') {
            const int i = atoi(k.c_str()) - 1;
            if (i >= 0 && i < kOpts) g_opts[i].on = !g_opts[i].on;
            continue;
        }
        if (k == "i") {
            if (game.empty()) { printf("  Press F first and type the game folder.\n"); continue; }
            const uint64_t need = WantedBytes();
            const int64_t free = FreeBytes(game);
            if (free >= 0 && uint64_t(free) < need + (300ull << 20)) {
                printf("  Only %s free there; this needs up to about %s (less for files you already have).\n", Mb(uint64_t(free)).c_str(), Mb(need).c_str());
                if (Lower(Ask("  Install anyway? (y/N) ")) != "y") continue;
            }
            printf("\n");
            Install(game);
            WriteLogFile();
            WaitEnter();
            return 0;
        }
        if (k == "u") {
            if (game.empty()) { printf("  Press F first and type the game folder.\n"); continue; }
            printf("\n  Remove the Party Edition mod from this game folder?\n  Everything it added goes, including your own stages, skins, music, presets and settings (the party_* folders and party.ini). This can't be undone.\n");
            if (Lower(Ask("  Uninstall? (y/N) ")) != "y") continue;
            Uninstall(game);
            WriteLogFile();
            WaitEnter();
            return 0;
        }
    }
}

std::string SelfPath(const char* argv0) {
#ifdef _WIN32
    return argv0;
#else
    char b[4096];
    const ssize_t n = readlink("/proc/self/exe", b, sizeof(b) - 1);
    if (n > 0) { b[n] = 0; return b; }
    return argv0;
#endif
}
void Usage() {
    printf("MvC2 Party Edition setup for Linux / Steam Deck\n"
           "  (no arguments)            the menu\n"
           "  --install [<game folder>] install without questions (the folder is found through Steam if left out)\n"
           "  --uninstall [<game folder>]\n"
           "  --find                    print the game folder found through Steam\n"
           "  options for --install: --noours --nocota --nomsh --noxvsf --nomshvsf --nomvc --noexamples --nopalettes --notracks --replace\n"
           "  --text                    the text menu instead of the window\n"
           "  The log goes to $TMPDIR (or /tmp)/MvC2PartySetup.log.\n");
}
#include "installer_gui.h"
}  // namespace

int main(int argc, char** argv) {
    g_self = SelfPath(argv[0]);
    g_tty = isatty(1) && isatty(0);
    std::string mode, folder, shot, shotDialog;
    int shotOpen = -1;
    bool text = false, shotBusy = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a.size() > 1 && a[0] == '/' && a.find('/', 1) == std::string::npos) a = "--" + a.substr(1);   // (Windows-style /install, /noours ...)
        if (a == "--install" || a == "--uninstall" || a == "--find") {
            mode = a;
            if (i + 1 < argc && argv[i + 1][0] != '-') folder = Trim(argv[++i]);
        } else if (a == "--help" || a == "-h") { Usage(); return 0; }
        else if (a == "--text") text = true;
        else if (a == "--folder" && i + 1 < argc) { folder = argv[++i]; }   // (from an older setup that downloaded this one)
        else if (a == "--uptest" && i + 3 < argc) { g_upUrl = argv[++i]; g_upMine = argv[++i]; g_upDownloads = argv[++i]; }   // test: <address of the list> <version to pretend> <where downloads may come from>
        else if (a == "--check-update") mode = a;
        else if (a == "--x11-check") mode = a;
        else if (a == "--screenshot" && i + 1 < argc) shot = argv[++i];   // (tests: the window drawn into a PNG)
        else if (a == "--shot-open" && i + 1 < argc) shotOpen = atoi(argv[++i]);
        else if (a == "--shot-dialog" && i + 1 < argc) shotDialog = argv[++i];
        else if (a == "--shot-folder" && i + 1 < argc) folder = argv[++i];
        else if (a == "--shot-busy") shotBusy = true;
        else if (a == "--shot-scale" && i + 1 < argc) g_shotScale = atoi(argv[++i]);
        else {
            bool known = false;
            for (Opt& o : g_opts) if (a == o.flag) { o.on = o.group == -2; known = true; }
            if (!known) { fprintf(stderr, "unknown option: %s\n", argv[i]); Usage(); return 2; }
        }
    }
    const bool payload = ScanPayload();
    if (!shot.empty()) { g_gui = true; return gui::Screenshot(shot, shotOpen, shotDialog, shotBusy, folder); }
#ifndef _WIN32
    if (mode == "--x11-check") {   // (tests: connect to the display and read it, no window)
        x11::Conn c;
        std::string why;
        if (!c.Open(why)) { printf("no X: %s\n", why.c_str()); return 1; }
        const bool km = c.LoadKeymap();
        const uint32_t a = c.Atom("WM_DELETE_WINDOW");
        printf("X ok: screen %dx%d depth %d, keymap %s (%d per key), WM_DELETE_WINDOW=%u, max request %u\n", c.screenW, c.screenH, c.depth, km ? "ok" : "FAILED", c.keysPerCode, a, c.maxReq);
        return 0;
    }
    if (mode.empty() && !text && !getenv("MVC2SETUP_IN_TERMINAL")) {   // the window (the text menu if no window can open)
        std::string why;
        g_gui = true;
        if (gui::Run(why, folder)) return 0;
        g_gui = false;
        {
            std::lock_guard<std::mutex> l(g_logMutex);
            g_lines.clear();
            g_logText.clear();
        }
        fprintf(stderr, "(no window: %s; using the text menu)\n", why.c_str());
    }
    // Double-clicked in the file manager without a window (no terminal): open Konsole with this program in it.
    if (mode.empty() && !isatty(0) && !getenv("MVC2SETUP_IN_TERMINAL") && (getenv("DISPLAY") || getenv("WAYLAND_DISPLAY"))) {
        setenv("MVC2SETUP_IN_TERMINAL", "1", 1);
        execlp("konsole", "konsole", "-e", g_self.c_str(), "--text", static_cast<char*>(nullptr));
        execlp("xterm", "xterm", "-e", g_self.c_str(), "--text", static_cast<char*>(nullptr));
    }
#endif
    if (mode == "--check-update") {   // (tests: what GitHub says)
        CheckForUpdate();
        printf("ok %d newer %d version %s size %llu sha %s\n%s\n%s\n", g_up.ok, g_up.newer, g_up.version.c_str(), static_cast<unsigned long long>(g_up.size), g_up.sha256.c_str(), g_up.url.c_str(), g_up.notes.c_str());
        return g_up.ok ? 0 : 1;
    }
    if (mode == "--find") {
        const std::string g = FindGame();
        printf("%s\n", g.empty() ? "(not found)" : g.c_str());
        return g.empty() ? 1 : 0;
    }
    if (!mode.empty()) {
        g_silent = true;
        if (folder.empty()) folder = FindGame();
        if (folder.empty()) { Log("Couldn't find the game through Steam: give its folder after " + mode + "."); WriteLogFile(); return 1; }
        if (!payload && mode == "--install") { Log("This installer is damaged (no files inside). Download it again."); WriteLogFile(); return 1; }
        const bool ok = mode == "--install" ? Install(folder) : Uninstall(folder);
        WriteLogFile();
        return ok ? 0 : 1;
    }
    if (!payload) printf("(No files inside this installer: build it with src\\tools\\makelinuxinstaller.ps1.)\n");
    return Menu(folder);
}
