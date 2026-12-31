#include "editsrv.h"
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "sprdata.h"
#include "skins.h"
#include "sndrep.h"
#include "artrep.h"
#include "gamemute.h"
#include "simul.h"
#include "selgame.h"
#include "presets.h"
#include "fxcolors.h"
#include "shadow.h"
#include "atmos.h"
#include "shaderfx.h"
#include "stagecfg.h"
#include "stagelight.h"
#include "music.h"
#include "selfx.h"
#include "hyperbg.h"
#include "customstage.h"
#ifndef PARTY_OFFLINE
#include "boxedit.h"
#include "menuovl.h"
#include "testkeys.h"
#include "game.h"
#endif
#include "input.h"          // (offline: PlayerLayout / ControlsJson only, offline_stubs.cpp)
#include "platdefaults.h"   // (also in the offline editor: header only)
#include "drshared.h"       // Danger Room presets / stage filters (header only too)
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <thread>

namespace editsrv {
namespace {

std::wstring g_editorDir, g_paletteDir;
void (*g_log)(const char*) = nullptr;
volatile LONG g_started = 0;
bool g_offline = false;   // party_editor.exe (offline_main.cpp): no game behind the server
// open editor tabs (offline: the exe quits when the last one closes): tab id -> GetTickCount of its last ping
SRWLOCK g_tabLock = SRWLOCK_INIT;
std::vector<std::pair<std::string, DWORD>> g_tabs;
bool g_tabSeen = false;

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}

// The port in use (QoL review 2026-12-19): 0 = not listening yet, -1 = no port could be had. The game's server is
// always on kPort; party_editor.exe tries kPort .. kPort + 10 when another program holds it.
std::atomic<int> g_port{0};
int PortNow() { const int p = g_port.load(); return p > 0 ? p : kPort; }

bool SendAllOk(SOCKET s, const char* p, size_t n) {
    while (n > 0) {
        int k = send(s, p, static_cast<int>(n > 65536 ? 65536 : n), 0);
        if (k <= 0) return false;
        p += k; n -= size_t(k);
    }
    return true;
}
void SendAll(SOCKET s, const char* p, size_t n) { SendAllOk(s, p, n); }

// Each connection has its own thread; the request handler runs under one lock (QoL review 2026-12-19). Its reply is
// kept here and sent after the lock is let go, so a slow client never holds up the others (big bodies go straight out).
thread_local std::string* t_out = nullptr;
constexpr size_t kBufMax = 8u << 20;
void Emit(SOCKET s, const char* p, size_t n) {
    if (t_out && t_out->size() + n <= kBufMax) { t_out->append(p, n); return; }
    if (t_out && !t_out->empty()) { SendAll(s, t_out->data(), t_out->size()); t_out->clear(); }
    SendAll(s, p, n);
}
const char* StatusText(int code) {
    switch (code) {
    case 200: return "OK";
    case 304: return "Not Modified";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 415: return "Unsupported Media Type";
    case 500: return "Internal Server Error";
    }
    return "Error";
}
// cache: the Cache-Control value; extra: more header lines, each ending in \r\n
void Reply(SOCKET s, int code, const char* type, const void* body, size_t len, const char* cache = "no-store",
           const std::string& extra = std::string()) {
    char hdr[256];
    int n = snprintf(hdr, sizeof(hdr), "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: %s\r\n",
                     code, StatusText(code), type, len, cache);
    std::string h(hdr, size_t(n > 0 ? n : 0));
    h += extra;
    h += "Connection: close\r\n\r\n";
    Emit(s, h.data(), h.size());
    if (len) Emit(s, static_cast<const char*>(body), len);
}
// Static files and the game's character files: the browser keeps them and asks again with If-None-Match (QoL review 2026-12-19)
void ReplyNotModified(SOCKET s, const std::string& etag) {
    const std::string h = "HTTP/1.1 304 Not Modified\r\nETag: " + etag + "\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n";
    Emit(s, h.data(), h.size());
}
// a request header's value (headers: lower-cased, starting with "\r\n"; name: lower case, no colon) or ""
std::string HeaderVal(const std::string& headers, const char* name) {
    const std::string k = std::string("\r\n") + name + ":";
    size_t p = headers.find(k);
    if (p == std::string::npos) return std::string();
    p += k.size();
    size_t e = headers.find("\r\n", p);
    std::string v = headers.substr(p, e == std::string::npos ? std::string::npos : e - p);
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();
    return v;
}
bool EtagMatches(const std::string& headers, const std::string& etag) {
    const std::string inm = HeaderVal(headers, "if-none-match");
    std::string bare = etag;   // (quotes / W/ prefix not needed to match)
    bare.erase(std::remove(bare.begin(), bare.end(), '"'), bare.end());
    return !inm.empty() && !bare.empty() && (inm == "*" || inm.find(bare) != std::string::npos);
}
// ,"team1Color":"#rrggbb","team1Custom":0|1,... (the colour in use; custom = set in the editor, else the player colour)
// Advanced / performance switches (party.ini [debug]): ,"perfWine":0|1,"perf":{"<key>":{"v":-1|0|1,"d":0|1},...}
// v -1 = not in party.ini (this platform's default d applies, platdefaults.h).
std::string PerfJson() {
    const std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
    std::string s = std::string(",\"perfWine\":") + (plat::OnWine() ? "1" : "0") + ",\"perf\":{";
    const struct { const char* k; const wchar_t* wk; int d; } keys[] = {
        {"noMerge", L"noMerge", plat::DefNoMerge()}, {"gpuOverlap", L"gpuOverlap", plat::DefGpuOverlap()},
        {"maskUnbind", L"maskUnbind", plat::DefMaskUnbind()}, {"mrtToggle", L"mrtToggle", plat::DefMrtToggle()}};
    bool first = true;
    for (const auto& k : keys) {
        int v = int(GetPrivateProfileIntW(L"debug", k.wk, -1, ini.c_str()));
        if (v != -1) v = v ? 1 : 0;
        s += std::string(first ? "" : ",") + "\"" + k.k + "\":{\"v\":" + std::to_string(v) + ",\"d\":" + std::to_string(k.d) + "}";
        first = false;
    }
    return s + "}";
}
std::string TeamColorsJson() {
    std::string o;
    for (int tm = 0; tm < 2; tm++) {
        char b[96];
        sprintf_s(b, ",\"team%dColor\":\"#%06x\",\"team%dCustom\":%d", tm + 1, unsigned(selgame::TeamColorArgb(tm) & 0xFFFFFF), tm + 1,
                  selgame::TeamColorSetting(tm) >= 0 ? 1 : 0);
        o += b;
    }
    return o;
}
void ReplyText(SOCKET s, int code, const std::string& t, const char* type = "text/plain") {
    Reply(s, code, type, t.data(), t.size());
}

bool ReadWholeFile(const std::wstring& path, std::string* out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    out->resize(n > 0 ? size_t(n) : 0);
    size_t r = n > 0 ? fread(&(*out)[0], 1, size_t(n), f) : 0;
    fclose(f);
    return r == out->size();
}

// Whole user files are written to "<path>.tmp" and renamed over the old one, so a crash or a full disk never leaves
// half a file (QoL review 2026-12-19).
bool WriteFileAtomic(const std::wstring& path, const void* data, size_t n) {
    const std::wstring tmp = path + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") || !f) return false;
    bool ok = n == 0 || fwrite(data, 1, n, f) == n;
    ok = fflush(f) == 0 && ok;
    ok = fclose(f) == 0 && ok;
    if (ok) ok = MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!ok) DeleteFileW(tmp.c_str());
    return ok;
}
bool WriteFileAtomic(const std::wstring& path, const std::string& s) { return WriteFileAtomic(path, s.data(), s.size()); }

bool SafeName(const std::string& s) {
    if (s.empty() || s.size() > 48) return false;
    for (char c : s) if (!(isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == ' ')) return false;
    return true;
}

std::wstring Widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }

std::string UrlDecode(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size()) { o += static_cast<char>(strtol(s.substr(i + 1, 2).c_str(), nullptr, 16)); i += 2; }
        else if (s[i] == '+') o += ' ';
        else o += s[i];
    }
    return o;
}

// ---- MvC2 sounds: read straight from the collection's game_5s.arc (MT ARC: "ARC\0", u16 ver, u16 count,
// 80-byte entries {name[64], u32 type, u32 compressed size, u32 size | flags, u32 offset}, zlib data).
struct ArcEntry { std::string name; uint32_t type, csize, size, off; int index; };
std::vector<ArcEntry> g_sndEntries;
std::wstring g_sndArc;
SRWLOCK g_sndLock = SRWLOCK_INIT;

bool LoadSoundIndex() {
    AcquireSRWLockExclusive(&g_sndLock);
    bool ok = !g_sndEntries.empty();
    if (!ok) {
        std::wstring game = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/"));
        g_sndArc = game + L"\\nativeDX11x64\\arc\\pc\\game_5s.arc";
        FILE* f = nullptr;
        if (!_wfopen_s(&f, g_sndArc.c_str(), L"rb") && f) {
            uint8_t hdr[8] = {};
            if (fread(hdr, 1, 8, f) == 8 && !memcmp(hdr, "ARC\0", 4)) {
                uint16_t n = uint16_t(hdr[6] | hdr[7] << 8);
                std::vector<uint8_t> tab(size_t(n) * 80);
                if (fread(tab.data(), 1, tab.size(), f) == tab.size()) {
                    for (int i = 0; i < n; i++) {
                        const uint8_t* e = &tab[size_t(i) * 80];
                        ArcEntry a;
                        a.name.assign(reinterpret_cast<const char*>(e), strnlen(reinterpret_cast<const char*>(e), 64));
                        if (a.name.rfind("sound\\se\\mvc2\\", 0) != 0) continue;
                        memcpy(&a.type, e + 64, 4); memcpy(&a.csize, e + 68, 4); memcpy(&a.size, e + 72, 4); memcpy(&a.off, e + 76, 4);
                        a.size &= 0x00FFFFFF; a.index = i;
                        g_sndEntries.push_back(a);
                    }
                }
            }
            fclose(f);
        }
        ok = !g_sndEntries.empty();
        Logf("editsrv: %zu MvC2 sound entries in game_5s.arc", g_sndEntries.size());
    }
    ReleaseSRWLockExclusive(&g_sndLock);
    return ok;
}

bool SoundEntryBytes(int index, std::string* out) {
    if (!LoadSoundIndex()) return false;
    const ArcEntry* a = nullptr;
    for (const auto& e : g_sndEntries) if (e.index == index) { a = &e; break; }
    if (!a || a->csize > 4 * 1024 * 1024) return false;
    FILE* f = nullptr;
    if (_wfopen_s(&f, g_sndArc.c_str(), L"rb") || !f) return false;
    out->resize(a->csize);
    bool ok = !_fseeki64(f, a->off, SEEK_SET) && fread(&(*out)[0], 1, a->csize, f) == a->csize;
    fclose(f);
    return ok;
}

// ---- Game music (music.h) -------------------------------------------------------------------------------
std::wstring GameDir() { return g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")); }
// MvC2's data (per-character files, tile tables) comes from game memory only while MvC2 itself is the loaded game; with
// another collection game running (Marvel Super Heroes ...) the editor read nothing and said "can't reach the game"
// (TheSplitScreenGuy 2026-12-12). Then: the offline editor's cache, <game>\party_cache\editor (CacheThread wrote it on an MvC2 run).
std::wstring CachePath(int id) { wchar_t n[32]; swprintf_s(n, L"\\f_%03X.bin", id); return GameDir() + L"\\party_cache\\editor" + n; }
bool CharFileBytes(int id, std::vector<uint8_t>* d) {
    if (sprdata::FileBytes(id, d) && !d->empty()) return true;
#ifndef PARTY_OFFLINE
    std::string s;
    if (ReadWholeFile(CachePath(id), &s) && !s.empty()) { d->assign(s.begin(), s.end()); return true; }
#endif
    return false;
}
uint32_t CharFileSize(int id) {
    if (uint32_t n = sprdata::FileSize(id)) return n;
#ifndef PARTY_OFFLINE
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (GetFileAttributesExW(CachePath(id).c_str(), GetFileExInfoStandard, &fa)) return fa.nFileSizeLow;
#endif
    return 0;
}
bool CharTileTables(uint8_t out[2 * 8 * 512]) {
    if (sprdata::TileTables(out)) return true;
#ifndef PARTY_OFFLINE
    std::string s;
    if (ReadWholeFile(GameDir() + L"\\party_cache\\editor\\tiles.bin", &s) && s.size() == 2 * 8 * 512) { memcpy(out, s.data(), s.size()); return true; }
#endif
    return false;
}
bool MusicId(const std::string& s) {
    if (s.empty() || s.size() > 40) return false;
    for (char ch : s) if (!(isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-')) return false;
    return true;
}
// Like JsonEsc, but keeps line breaks and tabs (\r \n \t) for whole text files such as ini files: JsonEsc turns every
// control character into a space, which made the Danger Room page unable to read dangerroom.ini (QoL review 2026-12-19).
std::string JsonEscText(const std::string& s) {
    std::string o;
    for (char ch : s) {
        if (ch == '"' || ch == '\\') { o += '\\'; o += ch; }
        else if (ch == '\r') o += "\\r";
        else if (ch == '\n') o += "\\n";
        else if (ch == '\t') o += "\\t";
        else if (static_cast<unsigned char>(ch) < 0x20) o += ' ';
        else o += ch;
    }
    return o;
}
std::string JsonEsc(const std::string& s) {
    std::string o;
    for (char ch : s) {
        if (ch == '"' || ch == '\\') { o += '\\'; o += ch; }
        else if (static_cast<unsigned char>(ch) < 0x20) o += ' ';
        else o += ch;
    }
    return o;
}
// Songs of the collection's other games (src\tools\colltracks.py): the game plays them straight from their files
// (music.cpp); the editor lists them per game and serves the files (Ogg Vorbis, .sngw) to listen to / download.
struct CollSong { int tab; const char* path; uint32_t size, samples; const char* name; };
const CollSong kCollSongs[] = {
#include "colltracks.inc"
};
const char* const kCollGame[] = {"MVC2", "X-MEN", "MSH", "XVSF", "MSHVSF", "MVC", "PUNISHER"};
struct MusicLine { std::string id, gain, name; };
std::vector<MusicLine> ReadMusicIndex() {
    std::vector<MusicLine> v;
    std::string d;
    if (!ReadWholeFile(GameDir() + L"\\party_music\\tracks.txt", &d)) return v;
    size_t a = 0;
    while (a < d.size()) {
        size_t b = d.find('\n', a);
        std::string line = d.substr(a, b == std::string::npos ? std::string::npos : b - a);
        a = b == std::string::npos ? d.size() : b + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        size_t p1 = line.find('|'), p2 = p1 == std::string::npos ? p1 : line.find('|', p1 + 1);
        if (p2 == std::string::npos) continue;
        v.push_back({line.substr(0, p1), line.substr(p1 + 1, p2 - p1 - 1), line.substr(p2 + 1)});
    }
    return v;
}
bool WriteMusicIndex(const std::vector<MusicLine>& v) {
    std::wstring dir = GameDir() + L"\\party_music";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::string o;
    for (const auto& l : v) o += l.id + "|" + l.gain + "|" + l.name + "\n";
    return WriteFileAtomic(dir + L"\\tracks.txt", o);   // (write-through too, QoL review 2026-12-19)
}
void HandleMusic(SOCKET c, const std::string& path, const std::string& body, bool get, bool post) {
    const std::wstring dir = GameDir() + L"\\party_music";
    // Favourite songs (TheSplitScreenGuy 2026-12-18; the game's music selector stars them with X, music.h): party_music\favorites.ini
    // [favorites] songs=<file>|... (vanilla file / collection path / custom id, in the order starred).
    if (path == "/api/music-fav") {
        const std::wstring ini = dir + L"\\favorites.ini";
        if (post) {
            bool ok = body.size() < 64 * 1024;
            for (unsigned char ch : body) ok = ok && ch >= 32 && ch < 127;
            if (!ok) { ReplyText(c, 400, "bad list"); return; }
            CreateDirectoryW(dir.c_str(), nullptr);
            // the whole file at once (it holds only this key; music.cpp reads it with GetPrivateProfileString) (QoL review 2026-12-19)
            ok = WriteFileAtomic(ini, "[favorites]\r\nsongs=" + body + "\r\n");
            music::RequestReload();
            Logf("editsrv: favourite songs saved (%zu bytes)%s", body.size(), ok ? "" : " - FAILED");
            ReplyText(c, ok ? 200 : 500, ok ? "ok" : "not written");
            return;
        }
        std::vector<wchar_t> buf(32768);
        GetPrivateProfileStringW(L"favorites", L"songs", L"", buf.data(), DWORD(buf.size()), ini.c_str());
        std::string s;
        for (const wchar_t* q = buf.data(); *q; q++) s += *q < 128 ? char(*q) : '?';
        ReplyText(c, 200, "{\"songs\":\"" + JsonEsc(s) + "\"}", "application/json");
        return;
    }
    if (get && path == "/api/music") {
        std::string j = "{\"vanilla\":[";
        bool first = true;
        for (const auto& t : music::TracksCopy()) {
            if (t.custom || t.game) continue;   // (the collection's other games: /api/music/coll)
            j += std::string(first ? "" : ",") + "{\"file\":\"" + t.file + "\",\"name\":\"" + JsonEsc(t.name) + "\"}";
            first = false;
        }
        j += "],\"custom\":[";
        first = true;
        for (const auto& l : ReadMusicIndex()) {
            WIN32_FILE_ATTRIBUTE_DATA fa{};
            unsigned long long bytes = 0;
            if (GetFileAttributesExW((dir + L"\\" + Widen(l.id) + L".wav").c_str(), GetFileExInfoStandard, &fa))
                bytes = (unsigned long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow;
            j += std::string(first ? "" : ",") + "{\"id\":\"" + l.id + "\",\"name\":\"" + JsonEsc(l.name) + "\",\"gain\":" +
                 (l.gain.empty() ? "1" : l.gain) + ",\"bytes\":" + std::to_string(bytes) + "}";
            first = false;
        }
        ReplyText(c, 200, j + "]}", "application/json");
        return;
    }
    if (get && path == "/api/music/coll") {   // [{i, game, name, bytes, secs}] in the selector's order
        std::string j = "[";
        for (size_t i = 0; i < sizeof(kCollSongs) / sizeof(kCollSongs[0]); i++) {
            const CollSong& s = kCollSongs[i];
            char e[64];
            snprintf(e, sizeof(e), ",\"bytes\":%u,\"secs\":%u}", s.size, s.samples / 48000);
            j += std::string(i ? "," : "") + "{\"i\":" + std::to_string(i) + ",\"game\":\"" + kCollGame[s.tab] + "\",\"name\":\"" + JsonEsc(s.name) + "\",\"file\":\"" + JsonEsc(s.path) + "\"" + e;   // (file: stage.json "music")
        }
        ReplyText(c, 200, j + "]", "application/json");
        return;
    }
    if (get && path.rfind("/api/music/coll/", 0) == 0) {
        size_t i = size_t(strtoul(path.c_str() + 16, nullptr, 10));
        if (i >= sizeof(kCollSongs) / sizeof(kCollSongs[0])) { ReplyText(c, 404, "none"); return; }
        std::string d;
        if (!ReadWholeFile(GameDir() + L"\\nativeDX11x64\\" + Widen(kCollSongs[i].path) + L".sngw", &d)) { ReplyText(c, 404, "none"); return; }
        Reply(c, 200, "audio/ogg", d.data(), d.size());
        return;
    }    if (get && path.rfind("/api/music/vanilla/", 0) == 0) {
        std::string file = path.substr(19);
        if (!MusicId(file) || file.size() > 8) { ReplyText(c, 400, "bad name"); return; }
        std::string d;
        if (!ReadWholeFile(GameDir() + L"\\" + Widen(music::VanillaDir()) + L"\\" + Widen(file) + L".sngw", &d)) { ReplyText(c, 404, "none"); return; }
        Reply(c, 200, "audio/ogg", d.data(), d.size());
        return;
    }
    if (get && path.rfind("/api/music/custom/", 0) == 0) {
        std::string id = path.substr(18);
        if (!MusicId(id)) { ReplyText(c, 400, "bad id"); return; }
        std::string d;
        if (!ReadWholeFile(dir + L"\\" + Widen(id) + L".wav", &d)) { ReplyText(c, 404, "none"); return; }
        Reply(c, 200, "audio/wav", d.data(), d.size());
        return;
    }
    if (post && path.rfind("/api/music-up/", 0) == 0) {
        std::string rest = path.substr(14);
        size_t sl = rest.find('/');
        std::string id = rest.substr(0, sl);
        long long off = sl == std::string::npos ? -1 : _atoi64(rest.c_str() + sl + 1);
        if (!MusicId(id) || off < 0 || off > 400ll * 1024 * 1024) { ReplyText(c, 400, "bad path"); return; }
        if (off == 0 && (body.size() < 44 || body.compare(0, 4, "RIFF") || body.compare(8, 4, "WAVE"))) { ReplyText(c, 400, "not a wav"); return; }
        CreateDirectoryW(dir.c_str(), nullptr);
        FILE* f = nullptr;
        std::wstring p = dir + L"\\" + Widen(id) + L".wav";
        if (_wfopen_s(&f, p.c_str(), off == 0 ? L"wb" : L"r+b") || !f) { ReplyText(c, 500, "open failed"); return; }
        bool ok = !_fseeki64(f, off, SEEK_SET) && fwrite(body.data(), 1, body.size(), f) == body.size();
        fclose(f);
        if (!ok) { ReplyText(c, 500, "write failed"); return; }
        ReplyText(c, 200, "ok");
        return;
    }
    if (post && path.rfind("/api/music-meta/", 0) == 0) {
        std::string id = path.substr(16);
        size_t p1 = body.find('|');
        if (!MusicId(id) || p1 == std::string::npos) { ReplyText(c, 400, "bad request"); return; }
        if (GetFileAttributesW((dir + L"\\" + Widen(id) + L".wav").c_str()) == INVALID_FILE_ATTRIBUTES) { ReplyText(c, 404, "no file"); return; }
        double g = atof(body.substr(0, p1).c_str());
        if (!(g > 0.0 && g <= 4.0)) g = 1.0;
        std::string name = body.substr(p1 + 1);
        for (auto& ch : name) if (ch == '|' || static_cast<unsigned char>(ch) < 0x20) ch = ' ';
        if (name.size() > 60) name.resize(60);
        if (name.empty()) name = id;
        char gs[16];
        snprintf(gs, sizeof(gs), "%.2f", g);
        auto v = ReadMusicIndex();
        bool found = false;
        for (auto& l : v) if (l.id == id) { l.gain = gs; l.name = name; found = true; }
        if (!found) v.push_back({id, gs, name});
        if (!WriteMusicIndex(v)) { ReplyText(c, 500, "write failed"); return; }
        music::RequestReload();
        Logf("editsrv: music track %s saved (\"%s\", gain %s)", id.c_str(), name.c_str(), gs);
        ReplyText(c, 200, "ok");
        return;
    }
    if (post && path.rfind("/api/music-del/", 0) == 0) {
        std::string id = path.substr(15);
        if (!MusicId(id)) { ReplyText(c, 400, "bad id"); return; }
        auto v = ReadMusicIndex();
        v.erase(std::remove_if(v.begin(), v.end(), [&](const MusicLine& l) { return l.id == id; }), v.end());
        WriteMusicIndex(v);
        DeleteFileW((dir + L"\\" + Widen(id) + L".wav").c_str());
        music::RequestReload();
        Logf("editsrv: music track %s deleted", id.c_str());
        ReplyText(c, 200, "ok");
        return;
    }
    ReplyText(c, 405, "method");
}

// ==== QoL review 2026-12-19: trash, skin rename / duplicate, stage list details, presets version, backup / restore ====
std::mutex g_lock;   // held around Route: request handlers never run at the same time (as with the old single thread)
std::mutex g_bulk;   // a backup download / a restore (the download streams without g_lock)

std::string Utf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}
std::wstring FromUtf8(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
    return w;
}
std::string Stamp() {   // yyyyMMdd-HHmmss, local time
    SYSTEMTIME t;
    GetLocalTime(&t);
    char b[32];
    sprintf_s(b, "%04d%02d%02d-%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return b;
}
long long NowMs() {   // unix ms
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (long long)((((unsigned long long)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ull) / 10000ull);
}
std::wstring ParentOf(const std::wstring& p) { const size_t k = p.find_last_of(L"\\/"); return k == std::wstring::npos ? std::wstring() : p.substr(0, k); }
bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
bool IsDir(const std::wstring& p) { const DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
void MakeDirs(const std::wstring& dir) {
    for (size_t i = 1; i <= dir.size(); i++)
        if (i == dir.size() || dir[i] == L'\\') {
            if (dir[i - 1] == L':' || dir[i - 1] == L'\\') continue;
            CreateDirectoryW(dir.substr(0, i).c_str(), nullptr);
        }
}
// the entries of a folder (not . / ..), read first so f may move / delete them
template <class F> void ForEachIn(const std::wstring& dir, F f) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::pair<std::wstring, DWORD>> v;
    do {
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) v.emplace_back(fd.cFileName, fd.dwFileAttributes);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    for (const auto& e : v) f(e.first, e.second);
}
// moves a file or folder; a folder whose target exists is merged into it (files there replaced). Missing src = true.
bool MoveTree(const std::wstring& src, const std::wstring& dst) {
    const DWORD a = GetFileAttributesW(src.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return true;
    if (_wcsicmp(src.c_str(), dst.c_str()) == 0) return src == dst || MoveFileExW(src.c_str(), dst.c_str(), 0);   // case only
    MakeDirs(ParentOf(dst));
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) return MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!Exists(dst) && MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
    if (a & FILE_ATTRIBUTE_REPARSE_POINT) return false;
    CreateDirectoryW(dst.c_str(), nullptr);
    bool ok = true;
    ForEachIn(src, [&](const std::wstring& n, DWORD) { ok = MoveTree(src + L"\\" + n, dst + L"\\" + n) && ok; });
    RemoveDirectoryW(src.c_str());
    return ok;
}
bool CopyTree(const std::wstring& src, const std::wstring& dst) {   // (links skipped; existing files kept)
    const DWORD a = GetFileAttributesW(src.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return true;
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) { MakeDirs(ParentOf(dst)); return CopyFileW(src.c_str(), dst.c_str(), TRUE) != 0; }
    if (a & FILE_ATTRIBUTE_REPARSE_POINT) return true;
    MakeDirs(dst);
    bool ok = true;
    ForEachIn(src, [&](const std::wstring& n, DWORD) { ok = CopyTree(src + L"\\" + n, dst + L"\\" + n) && ok; });
    return ok;
}
bool DeleteTree(const std::wstring& p) {   // (a link is removed, never followed)
    const DWORD a = GetFileAttributesW(p.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return true;
    if (a & FILE_ATTRIBUTE_DIRECTORY) {
        if (!(a & FILE_ATTRIBUTE_REPARSE_POINT)) ForEachIn(p, [&](const std::wstring& n, DWORD) { DeleteTree(p + L"\\" + n); });
        return RemoveDirectoryW(p.c_str()) != 0;
    }
    if (a & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(p.c_str(), a & ~DWORD(FILE_ATTRIBUTE_READONLY));
    return DeleteFileW(p.c_str()) != 0;
}

// ---- A small JSON scanner: checks the text and finds values (spans) without building a tree (skins can be 4 MB of numbers).
struct JScan {
    const char* p;
    const char* e;
    void Ws() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++; }
    bool Lit(const char* w) {
        const size_t n = strlen(w);
        if (size_t(e - p) < n || memcmp(p, w, n)) return false;
        p += n;
        return true;
    }
    bool Str() {
        if (p >= e || *p != '"') return false;
        for (p++; p < e && *p != '"'; p++) {
            if (static_cast<unsigned char>(*p) < 0x20) return false;
            if (*p == '\\' && ++p >= e) return false;
        }
        if (p >= e) return false;
        p++;
        return true;
    }
    bool Val(int depth) {
        Ws();
        if (p >= e || depth > 200) return false;
        if (*p == '{' || *p == '[') {
            const bool obj = *p == '{';
            const char close = obj ? '}' : ']';
            p++;
            Ws();
            if (p < e && *p == close) { p++; return true; }
            for (;;) {
                if (obj) {
                    Ws();
                    if (!Str()) return false;
                    Ws();
                    if (p >= e || *p != ':') return false;
                    p++;
                }
                if (!Val(depth + 1)) return false;
                Ws();
                if (p < e && *p == ',') { p++; continue; }
                if (p < e && *p == close) { p++; return true; }
                return false;
            }
        }
        if (*p == '"') return Str();
        if (Lit("true") || Lit("false") || Lit("null")) return true;
        const char* s = p;
        bool digit = false;
        if (p < e && *p == '-') p++;
        while (p < e && (isdigit(static_cast<unsigned char>(*p)) || *p == '.' || *p == 'e' || *p == 'E' || *p == '+' || *p == '-')) {
            digit = digit || isdigit(static_cast<unsigned char>(*p));
            p++;
        }
        return p > s && digit;
    }
};
struct JMember { std::string key; size_t vb, ve; };   // value = t[vb, ve)
bool StrAt(const std::string& t, size_t vb, size_t ve, std::string* out) {   // a JSON string value -> UTF-8
    if (ve < vb + 2 || t[vb] != '"' || t[ve - 1] != '"') return false;
    out->clear();
    auto put = [&](unsigned cp) {
        if (cp < 0x80) *out += char(cp);
        else if (cp < 0x800) { *out += char(0xC0 | (cp >> 6)); *out += char(0x80 | (cp & 63)); }
        else if (cp < 0x10000) { *out += char(0xE0 | (cp >> 12)); *out += char(0x80 | ((cp >> 6) & 63)); *out += char(0x80 | (cp & 63)); }
        else { *out += char(0xF0 | (cp >> 18)); *out += char(0x80 | ((cp >> 12) & 63)); *out += char(0x80 | ((cp >> 6) & 63)); *out += char(0x80 | (cp & 63)); }
    };
    auto hex4 = [&](size_t at, unsigned* v) {
        if (at + 4 > ve - 1) return false;
        char h[5] = {t[at], t[at + 1], t[at + 2], t[at + 3], 0};
        char* end = nullptr;
        *v = unsigned(strtoul(h, &end, 16));
        return end == h + 4;
    };
    for (size_t i = vb + 1; i < ve - 1; i++) {
        const char ch = t[i];
        if (ch != '\\') { *out += ch; continue; }
        if (++i >= ve - 1) break;
        switch (t[i]) {
        case 'n': *out += '\n'; break;
        case 't': *out += '\t'; break;
        case 'r': *out += '\r'; break;
        case 'b': *out += '\b'; break;
        case 'f': *out += '\f'; break;
        case 'u': {
            unsigned cp = 0, lo = 0;
            if (!hex4(i + 1, &cp)) return false;
            i += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && i + 2 < ve - 1 && t[i + 1] == '\\' && t[i + 2] == 'u' && hex4(i + 3, &lo) && lo >= 0xDC00 && lo < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                i += 6;
            }
            put(cp);
            break;
        }
        default: *out += t[i]; break;
        }
    }
    return true;
}
// the members of the object that is t[b, e) exactly (whitespace around it allowed); false if it isn't one
bool Members(const std::string& t, size_t b, size_t e, std::vector<JMember>* out) {
    out->clear();
    JScan s{t.data() + b, t.data() + e};
    s.Ws();
    if (s.p >= s.e || *s.p != '{') return false;
    s.p++;
    s.Ws();
    if (s.p < s.e && *s.p == '}') { s.p++; s.Ws(); return s.p == s.e; }
    for (;;) {
        s.Ws();
        const size_t kb = size_t(s.p - t.data());
        if (!s.Str()) return false;
        JMember m{std::string(), 0, 0};
        StrAt(t, kb, size_t(s.p - t.data()), &m.key);
        s.Ws();
        if (s.p >= s.e || *s.p != ':') return false;
        s.p++;
        s.Ws();
        m.vb = size_t(s.p - t.data());
        if (!s.Val(0)) return false;
        m.ve = size_t(s.p - t.data());
        out->push_back(std::move(m));
        s.Ws();
        if (s.p < s.e && *s.p == ',') { s.p++; continue; }
        if (s.p < s.e && *s.p == '}') { s.p++; s.Ws(); return s.p == s.e; }
        return false;
    }
}
// the element spans of the array that is t[b, e) exactly; false if it isn't one
bool Elements(const std::string& t, size_t b, size_t e, std::vector<std::pair<size_t, size_t>>* out) {
    out->clear();
    JScan s{t.data() + b, t.data() + e};
    s.Ws();
    if (s.p >= s.e || *s.p != '[') return false;
    s.p++;
    s.Ws();
    if (s.p < s.e && *s.p == ']') { s.p++; s.Ws(); return s.p == s.e; }
    for (;;) {
        s.Ws();
        const size_t vb = size_t(s.p - t.data());
        if (!s.Val(0)) return false;
        out->emplace_back(vb, size_t(s.p - t.data()));
        s.Ws();
        if (s.p < s.e && *s.p == ',') { s.p++; continue; }
        if (s.p < s.e && *s.p == ']') { s.p++; s.Ws(); return s.p == s.e; }
        return false;
    }
}
const JMember* FindKey(const std::vector<JMember>& m, const char* k) {
    for (const auto& x : m) if (x.key == k) return &x;
    return nullptr;
}
bool FlagAt(const std::string& t, const JMember* m) {   // true / a non-zero number
    if (!m) return false;
    const std::string v = t.substr(m->vb, m->ve - m->vb);
    return v == "true" || (!v.empty() && (isdigit(static_cast<unsigned char>(v[0])) || v[0] == '-') && atof(v.c_str()) != 0.0);
}
std::string JsonQ(const std::string& s) {   // a JSON string (UTF-8 kept)
    std::string o = "\"";
    for (unsigned char ch : s) {
        if (ch == '"' || ch == '\\') { o += '\\'; o += char(ch); }
        else if (ch < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", ch); o += b; }
        else o += char(ch);
    }
    return o + "\"";
}
bool ValidStageId(const std::string& s) {   // as customstage.cpp ValidId
    if (s.empty() || s.size() > 40) return false;
    for (char ch : s) if (!(isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-')) return false;
    return true;
}

// ---- Trash: <game>\party_stages\_trash\<id>@<stamp>\ and <game>\party_palettes\_trash\<CH>\<file>@<stamp>\ (the layout
// of party_palettes\<CH>: <file>.json, sounds\<file>\, art\<file>\). Nothing reads these folders but the trash routes:
// the game and the list routes read party_stages\custom\* and party_palettes\<CH>\*.json only.
std::wstring StagesRoot() { return GameDir() + L"\\party_stages\\custom"; }
std::wstring StageTrashRoot() { return GameDir() + L"\\party_stages\\_trash"; }
std::wstring SkinTrashRoot() { return g_paletteDir + L"\\_trash"; }
std::wstring ChName(int ch) { wchar_t b[8]; swprintf_s(b, L"%02X", ch); return b; }
std::wstring ChDir(int ch) { return g_paletteDir + L"\\" + ChName(ch); }
std::wstring FreshTrashDir(const std::wstring& root, const std::wstring& base) {   // <root>\<base>@<stamp>[-n], not there yet
    const std::wstring st = Widen(Stamp());
    std::wstring d = root + L"\\" + base + L"@" + st;
    for (int k = 2; Exists(d) && k < 1000; k++) d = root + L"\\" + base + L"@" + st + L"-" + std::to_wstring(k);
    return d;
}
bool SharedArt(const std::string& file) { return _stricmp(file.c_str(), "_default") == 0; }   // art\_default = the Abyss forms' own art
// a skin's json with its sounds / art to the trash
bool TrashSkin(int ch, const std::string& file) {
    const std::wstring src = ChDir(ch), wf = Widen(file);
    const std::wstring dst = FreshTrashDir(SkinTrashRoot() + L"\\" + ChName(ch), wf);
    MakeDirs(dst);
    if (!MoveTree(src + L"\\" + wf + L".json", dst + L"\\" + wf + L".json")) { RemoveDirectoryW(dst.c_str()); return false; }
    MoveTree(src + L"\\sounds\\" + wf, dst + L"\\sounds\\" + wf);
    if (!SharedArt(file)) MoveTree(src + L"\\art\\" + wf, dst + L"\\art\\" + wf);
    return true;
}
// sounds / art folders left under a skin file name with no skin (a skin deleted before 2026-12-19): to the trash, so a
// new skin of that name doesn't pick them up
void TrashOrphans(int ch, const std::string& file) {
    const std::wstring wf = Widen(file), s = ChDir(ch) + L"\\sounds\\" + wf, a = ChDir(ch) + L"\\art\\" + wf;
    const bool hasArt = !SharedArt(file) && Exists(a);
    if (!Exists(s) && !hasArt) return;
    const std::wstring dst = FreshTrashDir(SkinTrashRoot() + L"\\" + ChName(ch), wf);
    MoveTree(s, dst + L"\\sounds\\" + wf);
    if (hasArt) MoveTree(a, dst + L"\\art\\" + wf);
}
int CountSkins(int ch) {
    int n = 0;
    ForEachIn(ChDir(ch), [&](const std::wstring& nm, DWORD a) {
        if (!(a & FILE_ATTRIBUTE_DIRECTORY) && nm.size() > 5 && _wcsicmp(nm.c_str() + nm.size() - 5, L".json") == 0) n++;
    });
    return n;
}
std::string NameInJson(const std::wstring& file, const std::string& def) {   // top-level "name" of a JSON file
    std::string text, name;
    std::vector<JMember> m;
    if (!ReadWholeFile(file, &text) || !Members(text, 0, text.size(), &m)) return def;
    const JMember* n = FindKey(m, "name");
    return n && StrAt(text, n->vb, n->ve, &name) && !name.empty() ? name : def;
}
// GET /api/trash -> {"stages":[{dir,id,name,when}],"skins":[{dir,char,name,file,when}]}, newest first
std::string TrashJson() {
    struct E { std::string when, json; };
    std::vector<E> st, sk;
    ForEachIn(StageTrashRoot(), [&](const std::wstring& n, DWORD a) {
        const size_t at = n.rfind(L'@');
        if (!(a & FILE_ATTRIBUTE_DIRECTORY) || at == std::wstring::npos) return;
        const std::string id = Utf8(n.substr(0, at)), when = Utf8(n.substr(at + 1));
        const std::string name = NameInJson(StageTrashRoot() + L"\\" + n + L"\\stage.json", id);
        st.push_back({when, "{\"dir\":" + JsonQ(Utf8(n)) + ",\"id\":" + JsonQ(id) + ",\"name\":" + JsonQ(name) + ",\"when\":" + JsonQ(when) + "}"});
    });
    ForEachIn(SkinTrashRoot(), [&](const std::wstring& cn, DWORD ca) {
        if (!(ca & FILE_ATTRIBUTE_DIRECTORY) || cn.size() != 2 || !iswxdigit(cn[0]) || !iswxdigit(cn[1])) return;
        const int ch = int(wcstol(cn.c_str(), nullptr, 16));
        ForEachIn(SkinTrashRoot() + L"\\" + cn, [&](const std::wstring& n, DWORD a) {
            const size_t at = n.rfind(L'@');
            if (!(a & FILE_ATTRIBUTE_DIRECTORY) || at == std::wstring::npos) return;
            const std::wstring wf = n.substr(0, at);
            const std::string file = Utf8(wf), when = Utf8(n.substr(at + 1));
            const std::string name = NameInJson(SkinTrashRoot() + L"\\" + cn + L"\\" + n + L"\\" + wf + L".json", file);
            sk.push_back({when, "{\"dir\":" + JsonQ(Utf8(n)) + ",\"char\":" + std::to_string(ch) + ",\"name\":" + JsonQ(name) +
                                ",\"file\":" + JsonQ(file) + ",\"when\":" + JsonQ(when) + "}"});
        });
    });
    auto newest = [](const E& x, const E& y) { return x.when > y.when; };
    std::stable_sort(st.begin(), st.end(), newest);
    std::stable_sort(sk.begin(), sk.end(), newest);
    std::string j = "{\"stages\":[";
    for (size_t i = 0; i < st.size(); i++) j += (i ? "," : "") + st[i].json;
    j += "],\"skins\":[";
    for (size_t i = 0; i < sk.size(); i++) j += (i ? "," : "") + sk[i].json;
    return j + "]}";
}
bool TrashDirName(const std::string& d, std::string* base) {   // "<base>@<stamp>" (letters, digits, space _ - @)
    const size_t at = d.rfind('@');
    if (d.empty() || d.size() > 80 || at == std::string::npos || at == 0 || at + 1 >= d.size()) return false;
    for (char ch : d) if (!(isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-' || ch == ' ' || ch == '@')) return false;
    *base = d.substr(0, at);
    return true;
}
// POST /api/trash-restore/stage/<dir>, /api/trash-restore/skin/<CH>/<dir>
void HandleTrashRestore(SOCKET c, const std::string& rest) {
    std::string base;
    if (rest.rfind("stage/", 0) == 0) {
        const std::string d = rest.substr(6);
        if (!TrashDirName(d, &base) || !ValidStageId(base)) { ReplyText(c, 400, "bad name"); return; }
        const std::wstring src = StageTrashRoot() + L"\\" + Widen(d), dst = StagesRoot() + L"\\" + Widen(base);
        if (!IsDir(src)) { ReplyText(c, 404, "not in the trash"); return; }
        if (Exists(dst)) { ReplyText(c, 409, "taken"); return; }
        MakeDirs(StagesRoot());
        const bool ok = MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_WRITE_THROUGH) != 0;
        Logf("editsrv: stage %s %s from the trash", base.c_str(), ok ? "restored" : "NOT restored");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "can't move it back");
        return;
    }
    if (rest.rfind("skin/", 0) == 0 && rest.size() > 8 && rest[7] == '/') {
        const std::string chs = rest.substr(5, 2), d = rest.substr(8);
        const int ch = isxdigit(static_cast<unsigned char>(chs[0])) && isxdigit(static_cast<unsigned char>(chs[1])) ? int(strtol(chs.c_str(), nullptr, 16)) : -1;
        if (ch < 0 || ch > 0x3A || !TrashDirName(d, &base) || !SafeName(base)) { ReplyText(c, 400, "bad name"); return; }
        const std::wstring src = SkinTrashRoot() + L"\\" + ChName(ch) + L"\\" + Widen(d), wf = Widen(base), dst = ChDir(ch);
        if (!IsDir(src)) { ReplyText(c, 404, "not in the trash"); return; }
        if (Exists(dst + L"\\" + wf + L".json")) { ReplyText(c, 409, "taken"); return; }
        if (Exists(src + L"\\" + wf + L".json") && CountSkins(ch) >= skins::kMax) { ReplyText(c, 409, "full"); return; }
        bool ok = MoveTree(src + L"\\" + wf + L".json", dst + L"\\" + wf + L".json");
        if (ok) {
            MoveTree(src + L"\\sounds\\" + wf, dst + L"\\sounds\\" + wf);
            if (!SharedArt(base)) MoveTree(src + L"\\art\\" + wf, dst + L"\\art\\" + wf);
            RemoveDirectoryW((src + L"\\sounds").c_str());
            RemoveDirectoryW((src + L"\\art").c_str());
            RemoveDirectoryW(src.c_str());
        }
        skins::Invalidate(ch);
        sndrep::Invalidate();
        artrep::Invalidate();
        Logf("editsrv: skin %02X/%s %s from the trash", ch, base.c_str(), ok ? "restored" : "NOT restored");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "can't move it back");
        return;
    }
    ReplyText(c, 400, "bad path");
}

// ---- Skin rename / duplicate: POST /api/skin-rename/<CH>/<file>, /api/skin-dup/<CH>/<file>, body = the new name
std::string SkinFileName(const std::string& n) {   // = the page's fileName(): [A-Za-z0-9 _-] kept, trimmed, 40 at most
    std::string o;
    for (unsigned char ch : n) if ((ch < 128 && isalnum(ch)) || ch == ' ' || ch == '_' || ch == '-') o += char(ch);
    const size_t a = o.find_first_not_of(' '), b = o.find_last_not_of(' ');
    o = a == std::string::npos ? std::string() : o.substr(a, b - a + 1);
    if (o.size() > 40) o.resize(40);
    return o;
}
std::string CleanSkinName(const std::string& body) {   // trimmed, no control characters, at most 64 bytes (whole UTF-8 characters)
    std::string s;
    for (unsigned char ch : body) s += ch < 0x20 || ch == 0x7F ? ' ' : char(ch);
    size_t a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
    s = a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    if (s.size() > 64) {
        size_t n = 64;
        while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) n--;
        s.resize(n);
        while (!s.empty() && s.back() == ' ') s.pop_back();
    }
    return s;
}
// the skin json with "name" / "file" (and "created" when >= 0) set; false if it isn't a JSON object
bool SkinJsonWith(const std::string& text, const std::string& name, const std::string& file, long long created, std::string* out) {
    std::vector<JMember> m;
    if (!Members(text, 0, text.size(), &m)) return false;
    struct Rep { size_t b, e; std::string v; };
    std::vector<Rep> reps;
    std::string add;
    auto set = [&](const char* k, const std::string& v) {
        if (const JMember* x = FindKey(m, k)) reps.push_back({x->vb, x->ve, v});
        else add += "\"" + std::string(k) + "\":" + v + ",";
    };
    set("name", JsonQ(name));
    set("file", JsonQ(file));
    if (created >= 0) set("created", std::to_string(created));
    std::sort(reps.begin(), reps.end(), [](const Rep& x, const Rep& y) { return x.b > y.b; });
    *out = text;
    for (const Rep& r : reps) out->replace(r.b, r.e - r.b, r.v);
    if (!add.empty()) {
        if (m.empty()) add.pop_back();
        out->insert(out->find('{') + 1, add);
    }
    return true;
}
// party_presets.json picks of character ch wearing skin `from` (presets name skins by their display name) -> `to`
bool RenameInPresets(int ch, const std::string& from, const std::string& to) {
    if (from == to) return true;
    std::string t = presets::ReadJson();
    std::vector<JMember> top, sizes, preset, pick;
    std::vector<std::pair<size_t, size_t>> list, picks, spans;
    if (!Members(t, 0, t.size(), &top)) return false;
    const JMember* all = FindKey(top, "presets");
    if (!all || !Members(t, all->vb, all->ve, &sizes)) return true;
    for (const JMember& sz : sizes) {
        if (!Elements(t, sz.vb, sz.ve, &list)) continue;
        for (const auto& pr : list) {
            if (!Members(t, pr.first, pr.second, &preset)) continue;
            const JMember* pk = FindKey(preset, "picks");
            if (!pk || !Elements(t, pk->vb, pk->ve, &picks)) continue;
            for (const auto& q : picks) {
                if (!Members(t, q.first, q.second, &pick)) continue;
                const JMember *chm = FindKey(pick, "char"), *sk = FindKey(pick, "skin");
                std::string s;
                if (chm && sk && atoi(t.c_str() + chm->vb) == ch && StrAt(t, sk->vb, sk->ve, &s) && s == from) spans.emplace_back(sk->vb, sk->ve);
            }
        }
    }
    if (spans.empty()) return true;
    std::sort(spans.begin(), spans.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
    for (const auto& s : spans) t.replace(s.first, s.second - s.first, JsonQ(to));
    std::string err;
    const bool ok = presets::WriteJson(t, &err);
    Logf("editsrv: %zu preset pick(s) of skin \"%s\" -> \"%s\"%s", spans.size(), from.c_str(), to.c_str(), ok ? "" : " - NOT SAVED");
    return ok;
}
void HandleSkinRenameDup(SOCKET c, bool dup, const std::string& rest, const std::string& body) {
    const size_t sl = rest.find('/');
    const std::string chs = sl == 2 ? rest.substr(0, 2) : std::string(), old = sl == std::string::npos ? std::string() : rest.substr(sl + 1);
    const int ch = chs.size() == 2 && isxdigit(static_cast<unsigned char>(chs[0])) && isxdigit(static_cast<unsigned char>(chs[1])) ? int(strtol(chs.c_str(), nullptr, 16)) : -1;
    if (ch < 0 || ch > 0x3A || !SafeName(old)) { ReplyText(c, 400, "bad path"); return; }
    const std::string name = CleanSkinName(body), file = SkinFileName(name);
    if (name.empty() || file.empty() || !SafeName(file)) { ReplyText(c, 400, "empty name"); return; }
    const std::wstring dir = ChDir(ch), oldPath = dir + L"\\" + Widen(old) + L".json", newPath = dir + L"\\" + Widen(file) + L".json";
    std::string text, out;
    if (!ReadWholeFile(oldPath, &text)) { ReplyText(c, 404, "no skin"); return; }
    const bool same = _stricmp(file.c_str(), old.c_str()) == 0;   // the same file (a new display name / letter case only)
    if ((dup && same) || (!same && Exists(newPath))) { ReplyText(c, 409, "taken"); return; }
    if (dup && CountSkins(ch) >= skins::kMax) { ReplyText(c, 409, "full"); return; }
    if (!SkinJsonWith(text, name, file, dup ? NowMs() : -1, &out)) { ReplyText(c, 500, "the skin file isn't valid JSON"); return; }
    const std::string oldName = NameInJson(oldPath, old);
    const std::wstring wo = Widen(old), wn = Widen(file);
    bool ok;
    if (dup) {
        TrashOrphans(ch, file);
        ok = WriteFileAtomic(newPath, out);
        if (ok) {
            CopyTree(dir + L"\\sounds\\" + wo, dir + L"\\sounds\\" + wn);
            if (!SharedArt(old) && !SharedArt(file)) CopyTree(dir + L"\\art\\" + wo, dir + L"\\art\\" + wn);
        }
    } else if (same) {
        ok = WriteFileAtomic(oldPath, out);
        if (ok && old != file) {   // letter case: rename the file and folders too
            MoveFileExW(oldPath.c_str(), newPath.c_str(), 0);
            MoveTree(dir + L"\\sounds\\" + wo, dir + L"\\sounds\\" + wn);
            if (!SharedArt(old)) MoveTree(dir + L"\\art\\" + wo, dir + L"\\art\\" + wn);
        }
    } else {
        TrashOrphans(ch, file);
        ok = WriteFileAtomic(newPath, out);
        if (ok) {
            DeleteFileW(oldPath.c_str());
            MoveTree(dir + L"\\sounds\\" + wo, dir + L"\\sounds\\" + wn);
            if (!SharedArt(old) && !SharedArt(file)) MoveTree(dir + L"\\art\\" + wo, dir + L"\\art\\" + wn);
        }
    }
    if (ok && !dup) RenameInPresets(ch, oldName, name);
    skins::Invalidate(ch);
    sndrep::Invalidate();
    artrep::Invalidate();
    Logf("editsrv: skin %02X/%s %s as \"%s\" (%s)%s", ch, old.c_str(), dup ? "duplicated" : "renamed", name.c_str(), file.c_str(), ok ? "" : " - FAILED");
    if (!ok) { ReplyText(c, 500, "not written"); return; }
    ReplyText(c, 200, "{\"file\":" + JsonQ(file) + ",\"name\":" + JsonQ(name) + "}", "application/json");
}

// ---- Stage list details (GET /api/cstage): read from each stage.json, kept per file until its size / time changes
struct StageMetaCache { FILETIME ft; unsigned long long size; std::string extra; };
std::map<std::wstring, StageMetaCache> g_stageMeta;   // (g_lock)
std::string StageMeta(const std::wstring& file) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &fa)) return std::string();
    const unsigned long long size = (unsigned long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow;
    auto it = g_stageMeta.find(file);
    if (it != g_stageMeta.end() && CompareFileTime(&it->second.ft, &fa.ftLastWriteTime) == 0 && it->second.size == size) return it->second.extra;
    std::string t, o, s;
    std::vector<JMember> m;
    std::vector<std::pair<size_t, size_t>> el;
    const bool okJ = ReadWholeFile(file, &t) && Members(t, 0, t.size(), &m);
    if (!okJ) m.clear();
    if (const JMember* tabs = FindKey(m, "tabs"); tabs && Elements(t, tabs->vb, tabs->ve, &el)) {
        o += ",\"tabs\":[";
        bool first = true;
        for (const auto& e : el) if (StrAt(t, e.first, e.second, &s)) { o += (first ? "" : ",") + JsonQ(s); first = false; }
        o += "]";
    }
    std::string plays = "both";
    if (const JMember* p = FindKey(m, "plays")) StrAt(t, p->vb, p->ve, &plays);
    const JMember* layers = FindKey(m, "layers");
    const size_t nLayers = layers && Elements(t, layers->vb, layers->ve, &el) ? el.size() : 0;
    auto isObj = [&](const char* k) { const JMember* x = FindKey(m, k); return x && t[x->vb] == '{'; };
    const unsigned long long ft = (unsigned long long)fa.ftLastWriteTime.dwHighDateTime << 32 | fa.ftLastWriteTime.dwLowDateTime;
    // (Danger Room filters, drshared.h: the same bits as the game's customstage::Entry::traits)
    const std::wstring sdir = file.substr(0, file.find_last_of(L'\\'));
    o += ",\"traits\":" + std::to_string(okJ ? drset::StageTraits(Utf8(sdir.substr(sdir.find_last_of(L'\\') + 1)), t) : 0);
    o += ",\"plays\":" + JsonQ(plays) + ",\"layers\":" + std::to_string(nLayers) +
         ",\"locked\":" + (FlagAt(t, FindKey(m, "locked")) ? "true" : "false") +
         ",\"disabled\":" + (FlagAt(t, FindKey(m, "disabled")) ? "true" : "false") +
         ",\"floorBreak\":" + (isObj("floorBreak") ? "true" : "false") + ",\"cycle\":" + (isObj("cycle") ? "true" : "false") +
         ",\"mtime\":" + std::to_string(ft > 116444736000000000ull ? (ft - 116444736000000000ull) / 10000000ull : 0);
    g_stageMeta[file] = {fa.ftLastWriteTime, size, o};
    return o;
}
// customstage::Api's list ({"match","stages":[{"id","name"}]}) with the details added to each stage
std::string StageListWithMeta(const std::string& list) {
    std::vector<JMember> top, st;
    std::vector<std::pair<size_t, size_t>> el;
    if (!Members(list, 0, list.size(), &top)) return list;
    const JMember* stages = FindKey(top, "stages");
    if (!stages || !Elements(list, stages->vb, stages->ve, &el)) return list;
    std::string o = list;
    for (size_t i = el.size(); i-- > 0;) {
        std::string id;
        if (!Members(list, el[i].first, el[i].second, &st) || st.empty() || list[el[i].second - 1] != '}') continue;
        const JMember* idm = FindKey(st, "id");
        if (!idm || !StrAt(list, idm->vb, idm->ve, &id) || !ValidStageId(id)) continue;
        o.insert(el[i].second - 1, StageMeta(StagesRoot() + L"\\" + Widen(id) + L"\\stage.json"));
    }
    return o;
}

// ---- Danger Room presets (drshared.h; the game only reads them): party_stages\dangerroom_presets.json
//   GET  /api/dangerroom-presets -> the file (the starter presets are written first if there is none), header
//        X-Presets-Version; a file that isn't valid comes as {"presets":[],"broken":true}
//   POST /api/dangerroom-presets (body: the whole file; X-Presets-Base: the version it was made from, 409 = changed since)
//        -> saved; a broken old file is kept as dangerroom_presets.broken.json
std::string DrPresetsVersion(const std::wstring& file) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &fa)) return "0";
    const unsigned long long t = (unsigned long long)fa.ftLastWriteTime.dwHighDateTime << 32 | fa.ftLastWriteTime.dwLowDateTime;
    return std::to_string(t) + "-" + std::to_string(fa.nFileSizeLow);
}
void HandleDrPresets(SOCKET c, const std::string& headers, const std::string& body, bool post) {
    const std::wstring dir = GameDir() + L"\\party_stages", file = dir + L"\\dangerroom_presets.json";
    std::string text, why;
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
        CreateDirectoryW(dir.c_str(), nullptr);
        WriteFileAtomic(file, drset::StarterPresets());
    }
    const std::string now = DrPresetsVersion(file);
    const bool ok = ReadWholeFile(file, &text) && drset::PresetsOk(text, &why);
    if (!post) {
        if (!ok) text = "{\"version\":1,\"presets\":[],\"broken\":true}";
        Reply(c, 200, "application/json", text.data(), text.size(), "no-store", "X-Presets-Version: " + now + "\r\n");
        return;
    }
    if (body.size() > 4u * 1024 * 1024 || !drset::PresetsOk(body, &why)) { ReplyText(c, 400, why.empty() ? "too big" : why); return; }
    const std::string base = HeaderVal(headers, "x-presets-base");
    int code = 200;
    std::string t = "ok";
    if (!base.empty() && base != now) { code = 409; t = "changed"; }
    else {
        if (!ok) CopyFileW(file.c_str(), (dir + L"\\dangerroom_presets.broken.json").c_str(), FALSE);
        if (!WriteFileAtomic(file, body)) { code = 500; t = "not written"; }
        Logf("editsrv: Danger Room presets saved (%zu bytes)%s", body.size(), code == 200 ? "" : " - FAILED");
    }
    Reply(c, code, "text/plain", t.data(), t.size(), "no-store", "X-Presets-Version: " + DrPresetsVersion(file) + "\r\n");
}

// ---- Presets version: "<last write (FILETIME)>-<size>" of party_presets.json, "0" = no file
// Controls page: 12 comma-separated actions 0..21.
bool ParseButtons(const std::string& v, uint32_t row[12]) {
    if (v.empty() || v.size() > 40 || v.find_first_not_of("0123456789,") != std::string::npos) return false;
    int n = 0;
    for (size_t at = 0; at <= v.size(); n++) {
        const size_t e = (std::min)(v.find(',', at), v.size());
        const int a = e > at && e - at <= 2 ? atoi(v.substr(at, e - at).c_str()) : -1;
        if (n >= 12 || a < 0 || a > 21) return false;
        row[n] = uint32_t(a);
        at = e + 1;
    }
    return n == 12;
}
bool ButtonPresetOk(const std::string& s) {   // <name>|<row> or <name>|<row>;<row>;... (six)
    const size_t bar = s.find('|');
    if (bar == std::string::npos || !bar || bar > 400) return false;
    for (size_t i = 0; i < bar; i++) if (!isalnum(static_cast<unsigned char>(s[i])) && !strchr("%-_.!~*'()", s[i])) return false;
    int n = 0;
    uint32_t row[12];
    for (size_t at = bar + 1; at <= s.size(); n++) {
        const size_t e = (std::min)(s.find(';', at), s.size());
        if (n >= 6 || !ParseButtons(s.substr(at, e - at), row)) return false;
        at = e + 1;
    }
    return n == 1 || n == 6;
}
std::string PresetsVersion() {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW((GameDir() + L"\\party_presets.json").c_str(), GetFileExInfoStandard, &fa)) return "0";
    const unsigned long long t = (unsigned long long)fa.ftLastWriteTime.dwHighDateTime << 32 | fa.ftLastWriteTime.dwLowDateTime;
    return std::to_string(t) + "-" + std::to_string((unsigned long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow);
}

#ifndef PARTY_OFFLINE
// /api/test/mem writes only a .bin under %TEMP% or a "dumps" folder (the test scripts' <project>\dumps\...)
bool MemDumpPathOk(const std::wstring& p) {
    if (p.size() < 7 || p[1] != L':' || p[2] != L'\\') return false;
    wchar_t full[1024];
    const DWORD n = GetFullPathNameW(p.c_str(), 1024, full, nullptr);
    if (!n || n >= 1024) return false;
    std::wstring low(full, n);
    for (auto& ch : low) ch = wchar_t(towlower(ch));
    if (low.size() < 5 || low.compare(low.size() - 4, 4, L".bin") != 0 || low.find(L':', 2) != std::wstring::npos) return false;
    if (low.find(L"\\dumps\\") != std::wstring::npos) return true;
    wchar_t tmp[MAX_PATH], longTmp[1024];
    DWORD tn = GetTempPathW(MAX_PATH, tmp);
    if (!tn || tn >= MAX_PATH) return false;
    DWORD ln = GetLongPathNameW(tmp, longTmp, 1024);
    std::wstring t = ln && ln < 1024 ? std::wstring(longTmp, ln) : std::wstring(tmp, tn);
    for (auto& ch : t) ch = wchar_t(towlower(ch));
    if (!t.empty() && t.back() != L'\\') t += L'\\';
    return low.rfind(t, 0) == 0;
}
#endif

// ---- Backup / restore: a stored (uncompressed) zip of the player's own files
uint32_t Crc32(uint32_t crc, const void* data, size_t n) {
    static uint32_t tab[256];
    static std::once_flag once;
    std::call_once(once, [] {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i;
            for (int k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            tab[i] = v;
        }
    });
    uint32_t c = ~crc;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; i++) c = tab[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}
void P16(std::string& o, unsigned v) { o += char(v & 0xFF); o += char((v >> 8) & 0xFF); }
void P32(std::string& o, uint32_t v) { P16(o, v & 0xFFFF); P16(o, v >> 16); }
uint16_t G16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t G32(const uint8_t* p) { return uint32_t(G16(p)) | uint32_t(G16(p + 2)) << 16; }
struct ZipSrc { std::wstring full; std::string name; unsigned long long size; FILETIME ft; };
void AddZipFile(const std::wstring& f, const std::string& name, std::vector<ZipSrc>* v) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(f.c_str(), GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return;
    v->push_back({f, name, (unsigned long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow, fa.ftLastWriteTime});
}
void AddZipTree(const std::wstring& dir, const std::string& rel, std::vector<ZipSrc>* v, bool skipTrash) {
    ForEachIn(dir, [&](const std::wstring& n, DWORD a) {
        if (a & FILE_ATTRIBUTE_REPARSE_POINT) return;
        const std::wstring f = dir + L"\\" + n;
        const std::string r = rel + "/" + Utf8(n);
        if (a & FILE_ATTRIBUTE_DIRECTORY) { if (!(skipTrash && _wcsicmp(n.c_str(), L"_trash") == 0)) AddZipTree(f, r, v, false); return; }
        if (n.size() > 4 && _wcsicmp(n.c_str() + n.size() - 4, L".tmp") == 0) return;   // (a write in progress)
        AddZipFile(f, r, v);
    });
}
// What a backup holds (paths relative to <game>; the restore allows the same, RestoreAllowed)
std::vector<ZipSrc> BackupList(bool stages) {
    const std::wstring g = GameDir();
    std::vector<ZipSrc> v;
    AddZipTree(g + L"\\party_palettes", "party_palettes", &v, true);   // skins, their sounds / art, box edits (<CH>\boxes), named palettes
    for (const char* f : {"party_presets.json", "party_fxcolors.json", "party_lights.json", "party.ini"}) AddZipFile(g + L"\\" + Widen(f), f, &v);
    AddZipTree(g + L"\\party_music", "party_music", &v, false);        // custom songs, tracks.txt, favourite songs
    ForEachIn(g + L"\\party_stages", [&](const std::wstring& n, DWORD a) {   // plays.ini, favorites.ini, dangerroom.ini, tabs.json ...
        const bool ini = n.size() > 4 && _wcsicmp(n.c_str() + n.size() - 4, L".ini") == 0, json = n.size() > 5 && _wcsicmp(n.c_str() + n.size() - 5, L".json") == 0;
        if (!(a & FILE_ATTRIBUTE_DIRECTORY) && (ini || json)) AddZipFile(g + L"\\party_stages\\" + n, "party_stages/" + Utf8(n), &v);
    });
    if (stages) AddZipTree(g + L"\\party_stages\\custom", "party_stages/custom", &v, false);
    return v;
}
bool RestoreAllowed(const std::string& rel) {   // rel: backslashes
    std::string l = rel;
    for (auto& ch : l) ch = char(tolower(static_cast<unsigned char>(ch)));
    if (l == "party_presets.json" || l == "party_fxcolors.json" || l == "party_lights.json" || l == "party.ini") return true;
    if (l.rfind("party_palettes\\", 0) == 0) return l.rfind("party_palettes\\_trash\\", 0) != 0;
    for (const char* x : {".exe", ".dll", ".bat", ".cmd", ".com", ".scr", ".ps1", ".vbs", ".js", ".lnk", ".msi", ".hta", ".url"}) { const size_t n = strlen(x); if (l.size() >= n && l.compare(l.size() - n, n, x) == 0) return false; }
    if (l.rfind("party_music\\", 0) == 0 || l.rfind("party_stages\\custom\\", 0) == 0) return true;
    if (l.rfind("party_stages\\", 0) == 0) {
        const std::string r = l.substr(13);
        return r.find('\\') == std::string::npos && ((r.size() > 4 && r.compare(r.size() - 4, 4, ".ini") == 0) || (r.size() > 5 && r.compare(r.size() - 5, 5, ".json") == 0));
    }
    return false;
}
bool SafeRelPath(const std::string& rel) {   // no "..", no drive / stream (':'), not absolute, no device names or odd characters
    if (rel.empty() || rel.size() > 400 || rel[0] == '\\' || rel.find(':') != std::string::npos || rel.find("..") != std::string::npos) return false;
    for (unsigned char ch : rel) if (ch < 0x20 || strchr("*?\"<>|/", ch)) return false;
    size_t a = 0;
    for (;;) {
        const size_t b = rel.find('\\', a);
        const std::string part = rel.substr(a, b == std::string::npos ? std::string::npos : b - a);
        if (part.empty() || part.back() == '.' || part.back() == ' ') return false;
        std::string stem = part.substr(0, part.find('.'));
        for (auto& ch : stem) ch = char(toupper(static_cast<unsigned char>(ch)));
        static const char* const kDev[] = {"CON", "PRN", "AUX", "NUL"};
        for (const char* d : kDev) if (stem == d) return false;
        if (stem.size() == 4 && (stem.rfind("COM", 0) == 0 || stem.rfind("LPT", 0) == 0) && isdigit(static_cast<unsigned char>(stem[3]))) return false;
        if (b == std::string::npos) return true;
        a = b + 1;
    }
}
// GET /api/backup?stages=0|1 -> the zip, streamed (no Content-Length; the connection closes at its end)
void HandleBackup(SOCKET c, bool stages) {
    std::lock_guard<std::mutex> bulk(g_bulk);
    std::vector<ZipSrc> v;
    {
        std::lock_guard<std::mutex> l(g_lock);
        v = BackupList(stages);
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    char created[32], fname[48];
    sprintf_s(created, "%04d-%02d-%02dT%02d:%02d:%02d", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    sprintf_s(fname, "Party backup %04d-%02d-%02d.zip", now.wYear, now.wMonth, now.wDay);
    const std::string manifest = std::string("{\"format\":\"mvc2-party-backup\",\"version\":1,\"created\":\"") + created +
                                 "\",\"stages\":" + (stages ? "true" : "false") + ",\"files\":" + std::to_string(v.size()) + "}\n";
    unsigned long long total = 22 + 76 + 2 * 11 + manifest.size();
    for (const auto& z : v) total += 76 + 2 * z.name.size() + z.size;
    if (total > 0xFFFFFFFFull || v.size() + 1 > 0xFFFF) {
        ReplyText(c, 413, "the backup would be over 4 GB (or 65535 files) - try it without the stages");
        return;
    }
    const std::string h = std::string("HTTP/1.1 200 OK\r\nContent-Type: application/zip\r\nContent-Disposition: attachment; filename=\"") +
                          fname + "\"\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
    if (!SendAllOk(c, h.data(), h.size())) return;
    uint64_t off = 0;
    std::string cd;
    unsigned count = 0;
    bool ok = true;
    auto put = [&](const void* p, size_t n) { if (ok) ok = SendAllOk(c, static_cast<const char*>(p), n); off += n; };
    auto head = [&](const std::string& name, uint32_t crc, uint32_t size, const FILETIME* ft) {
        WORD dd = 0x21, dt = 0;   // (1980-01-01 when unknown)
        FILETIME lft;
        if (ft && FileTimeToLocalFileTime(ft, &lft)) FileTimeToDosDateTime(&lft, &dd, &dt);
        std::string l;
        P32(l, 0x04034b50); P16(l, 20); P16(l, 0x0800); P16(l, 0); P16(l, dt); P16(l, dd);
        P32(l, crc); P32(l, size); P32(l, size); P16(l, unsigned(name.size())); P16(l, 0);
        l += name;
        P32(cd, 0x02014b50); P16(cd, 20); P16(cd, 20); P16(cd, 0x0800); P16(cd, 0); P16(cd, dt); P16(cd, dd);
        P32(cd, crc); P32(cd, size); P32(cd, size); P16(cd, unsigned(name.size())); P16(cd, 0); P16(cd, 0); P16(cd, 0); P16(cd, 0);
        P32(cd, 0); P32(cd, uint32_t(off));
        cd += name;
        put(l.data(), l.size());
        count++;
    };
    head("backup.json", Crc32(0, manifest.data(), manifest.size()), uint32_t(manifest.size()), nullptr);
    put(manifest.data(), manifest.size());
    std::vector<char> buf;
    for (const auto& z : v) {
        if (!ok) break;
        FILE* f = nullptr;
        if (_wfopen_s(&f, z.full.c_str(), L"rb") || !f) continue;
        _fseeki64(f, 0, SEEK_END);
        const long long size = _ftelli64(f);
        _fseeki64(f, 0, SEEK_SET);
        if (size < 0 || off + 76 + 2 * z.name.size() + (unsigned long long)size > 0xFFFFFFF0ull) { fclose(f); ok = false; break; }
        const size_t n = size_t(size);
        if (n <= (64u << 20)) {   // read once
            buf.resize(n);
            const size_t got = n ? fread(buf.data(), 1, n, f) : 0;
            fclose(f);
            if (got != n) continue;
            head(z.name, Crc32(0, buf.data(), n), uint32_t(n), &z.ft);
            put(buf.data(), n);
        } else {                  // big: the CRC first, then the bytes
            buf.resize(1u << 20);
            uint32_t crc = 0;
            size_t left = n, k;
            while (left && (k = fread(buf.data(), 1, std::min(left, buf.size()), f)) > 0) { crc = Crc32(crc, buf.data(), k); left -= k; }
            if (left) { fclose(f); continue; }
            _fseeki64(f, 0, SEEK_SET);
            head(z.name, crc, uint32_t(n), &z.ft);
            left = n;
            while (left && ok) {
                k = fread(buf.data(), 1, std::min(left, buf.size()), f);
                if (!k) { std::fill(buf.begin(), buf.end(), char(0)); k = std::min(left, buf.size()); }   // (shrank meanwhile: keep the sizes)
                put(buf.data(), k);
                left -= k;
            }
            fclose(f);
        }
    }
    if (ok) {
        std::string e;
        P32(e, 0x06054b50); P16(e, 0); P16(e, 0); P16(e, count); P16(e, count); P32(e, uint32_t(cd.size())); P32(e, uint32_t(off)); P16(e, 0);
        put(cd.data(), cd.size());
        put(e.data(), e.size());
    }
    Logf("editsrv: backup%s: %u files, %.1f MB%s", stages ? " with stages" : "", count, off / 1048576.0, ok ? "" : " - CUT OFF");
}
// The zip (a temp file) into <game>; files it replaces go to party_backup_before_restore\<stamp>\ first.
// -> status; *out = the reply
int RestoreZip(const std::wstring& zip, std::string* out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, zip.c_str(), L"rb") || !f) { *out = "can't read the upload"; return 500; }
    struct Closer { FILE* f; ~Closer() { fclose(f); } } closer{f};
    _fseeki64(f, 0, SEEK_END);
    const long long zsize = _ftelli64(f);
    const size_t tail = size_t(std::min<long long>(zsize, 65557));
    std::vector<uint8_t> t(tail);
    if (tail < 22 || _fseeki64(f, zsize - (long long)tail, SEEK_SET) || fread(t.data(), 1, tail, f) != tail) { *out = "not a zip"; return 400; }
    size_t eocd = std::string::npos;
    for (size_t i = tail - 22 + 1; i-- > 0;) if (G32(&t[i]) == 0x06054b50) { eocd = i; break; }
    if (eocd == std::string::npos) { *out = "not a zip"; return 400; }
    const unsigned n = G16(&t[eocd + 10]);
    const uint32_t cdSize = G32(&t[eocd + 12]), cdOff = G32(&t[eocd + 16]);
    if ((unsigned long long)cdOff + cdSize > (unsigned long long)zsize || cdSize > (64u << 20)) { *out = "broken zip"; return 400; }
    std::vector<uint8_t> cd(cdSize);
    if (_fseeki64(f, cdOff, SEEK_SET) || (cdSize && fread(cd.data(), 1, cdSize, f) != cdSize)) { *out = "broken zip"; return 400; }
    struct Ent { std::string name; uint32_t crc, size, lho; };
    std::vector<Ent> ents;
    unsigned long long total = 0;
    size_t p = 0;
    for (unsigned i = 0; i < n; i++) {
        if (p + 46 > cd.size() || G32(&cd[p]) != 0x02014b50) { *out = "broken zip"; return 400; }
        const unsigned flags = G16(&cd[p + 8]), method = G16(&cd[p + 10]), nl = G16(&cd[p + 28]), xl = G16(&cd[p + 30]), cl = G16(&cd[p + 32]);
        const uint32_t crc = G32(&cd[p + 16]), csize = G32(&cd[p + 20]), usize = G32(&cd[p + 24]), lho = G32(&cd[p + 42]);
        if (p + 46 + nl > cd.size()) { *out = "broken zip"; return 400; }
        std::string name(reinterpret_cast<const char*>(&cd[p + 46]), nl);
        if ((flags & 1) || method != 0 || csize != usize) { *out = "only uncompressed zips (the editor's own backups) can be restored"; return 415; }
        ents.push_back({name, crc, usize, lho});
        total += usize;
        if (total > (unsigned long long)zsize) { *out = "broken zip"; return 400; }   // (entries sharing one piece of data)
        p += 46 + size_t(nl) + xl + cl;
    }
    // where an entry's bytes start (its local header) -> -1 if broken
    auto dataAt = [&](const Ent& e) -> long long {
        uint8_t lh[30];
        if (_fseeki64(f, e.lho, SEEK_SET) || fread(lh, 1, 30, f) != 30 || G32(lh) != 0x04034b50) return -1;
        const long long at = (long long)e.lho + 30 + G16(lh + 26) + G16(lh + 28);
        return at + e.size <= zsize ? at : -1;
    };
    bool manifest = false;
    for (const Ent& e : ents) {
        if (e.name != "backup.json" || e.size > 65536) continue;
        const long long at = dataAt(e);
        std::string m(e.size, '\0');
        std::vector<JMember> mm;
        std::string fmt;
        if (at >= 0 && !_fseeki64(f, at, SEEK_SET) && (m.empty() || fread(&m[0], 1, m.size(), f) == m.size()) && Members(m, 0, m.size(), &mm))
            if (const JMember* x = FindKey(mm, "format")) manifest = StrAt(m, x->vb, x->ve, &fmt) && fmt == "mvc2-party-backup";
    }
    if (!manifest) { *out = "not a Party backup (no backup.json)"; return 400; }
    const std::wstring g = GameDir();
    const std::string stamp = Stamp(), savedRel = "party_backup_before_restore\\" + stamp;
    const std::wstring saved = g + L"\\" + FromUtf8(savedRel);
    int restored = 0, skipped = 0, bad = 0;
    bool presetsBack = false;
    std::vector<char> buf(1u << 20);
    for (const Ent& e : ents) {
        std::string rel = e.name;
        for (auto& ch : rel) if (ch == '/') ch = '\\';
        if (rel == "backup.json" || (!rel.empty() && rel.back() == '\\')) continue;   // (folders)
        if (!SafeRelPath(rel) || !RestoreAllowed(rel)) { skipped++; continue; }
        const long long at = dataAt(e);
        if (at < 0 || _fseeki64(f, at, SEEK_SET)) { bad++; continue; }
        const std::wstring dest = g + L"\\" + FromUtf8(rel), tmp = dest + L".restore.tmp";
        MakeDirs(ParentOf(dest));
        FILE* o = nullptr;
        if (_wfopen_s(&o, tmp.c_str(), L"wb") || !o) { bad++; continue; }
        uint32_t crc = 0;
        size_t left = e.size, k = 1;
        bool wrote = true;
        while (left && wrote && (k = fread(buf.data(), 1, std::min(left, buf.size()), f)) > 0) {
            crc = Crc32(crc, buf.data(), k);
            wrote = fwrite(buf.data(), 1, k, o) == k;
            left -= k;
        }
        wrote = fclose(o) == 0 && wrote;
        if (left || !wrote || crc != e.crc) { DeleteFileW(tmp.c_str()); bad++; continue; }
        if (Exists(dest)) {   // keep the file it replaces
            const std::wstring keep = saved + L"\\" + FromUtf8(rel);
            MakeDirs(ParentOf(keep));
            if (!MoveFileExW(dest.c_str(), keep.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) && !CopyFileW(dest.c_str(), keep.c_str(), FALSE)) {
                DeleteFileW(tmp.c_str());
                bad++;
                continue;
            }
        }
        if (!MoveFileExW(tmp.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { DeleteFileW(tmp.c_str()); bad++; continue; }
        restored++;
        presetsBack = presetsBack || _stricmp(rel.c_str(), "party_presets.json") == 0;
    }
    // what the game keeps in memory: read again (party.ini settings, effect colours, stage lights: at the next start)
    for (int ch = 0; ch <= 0x3A; ch++) {
        skins::Invalidate(ch);
#ifndef PARTY_OFFLINE
        boxedit::Reload(ch);
#endif
    }
    sndrep::Invalidate();
    artrep::Invalidate();
    music::RequestReload();
    if (presetsBack) {   // (a write is what makes the game read the presets again)
        std::string err;
        presets::WriteJson(presets::ReadJson(), &err);
    }
    g_stageMeta.clear();
    Logf("editsrv: restore: %d files restored, %d not allowed, %d failed; replaced files in %s", restored, skipped, bad, savedRel.c_str());
    *out = "{\"restored\":" + std::to_string(restored) + ",\"saved\":" + JsonQ(savedRel) + ",\"skipped\":" + std::to_string(skipped) +
           ",\"failed\":" + std::to_string(bad) + "}";
    return 200;
}

void Route(SOCKET c, bool get, bool post, const std::string& path, const std::string& body, const std::string& headers) {

    // GET /api/mode -> {"offline":bool}: the editor shows the offline badge and hides live-only controls
    if (get && path == "/api/mode") {
        ReplyText(c, 200, std::string("{\"offline\":") + (g_offline ? "true" : "false") + "}", "application/json");
        return;
    }
#ifndef PARTY_OFFLINE
    // test tools without the game window in front (TheSplitScreenGuy 2026-12-06, menuovl::Shot / testkeys.h):
    //   POST /api/test/shot  body "<png path>|<scale>"  -> "WxH" (200) or the reason (500)
    //   POST /api/test/keys  body "<hold ms>|<gap ms>|<script>" (gamectl.ps1 keys syntax) -> starts it (409 busy)
    //   GET  /api/test/keys  -> "busy" / "idle"
    if (path.rfind("/api/test/", 0) == 0 && !input::DevKeys()) { ReplyText(c, 404, "not found"); return; }   // (test tools: party.ini [debug] devKeys=1)
    if (post && path == "/api/test/shot") {
        const size_t bar = body.rfind('|');
        const std::string p = bar == std::string::npos ? body : body.substr(0, bar);
        const double sc = bar == std::string::npos ? 1.0 : atof(body.c_str() + bar + 1);
        std::wstring wp(p.size() + 1, L'\0');
        wp.resize(size_t(std::max(0, MultiByteToWideChar(CP_UTF8, 0, p.data(), int(p.size()), &wp[0], int(wp.size())))));
        std::string msg;
        if (wp.size() < 5 || _wcsicmp(wp.c_str() + wp.size() - 4, L".png") != 0) { ReplyText(c, 400, "path must end in .png"); return; }
        const bool ok = menuovl::Shot(wp, sc, &msg);
        ReplyText(c, ok ? 200 : 500, msg);
        return;
    }
    //   POST /api/test/mem   body "<file path>|<offset>|<length>" (hex ok): the MvC2 state block's bytes there to a file
    //   (2026-12-07: finding the round timer for stage triggers by diffing dumps; reads guarded)
    if (post && path == "/api/test/mem") {
        const size_t b1 = body.find('|'), b2 = b1 == std::string::npos ? b1 : body.find('|', b1 + 1);
        if (b2 == std::string::npos) { ReplyText(c, 400, "body: path|offset|length"); return; }
        const std::string p = body.substr(0, b1);
        const size_t off = size_t(strtoull(body.c_str() + b1 + 1, nullptr, 0)), len = size_t(strtoull(body.c_str() + b2 + 1, nullptr, 0));
        if (len == 0 || len > 0x200000) { ReplyText(c, 400, "length 1..0x200000"); return; }
        std::wstring wp(p.size() + 1, L'\0');
        wp.resize(size_t(std::max(0, MultiByteToWideChar(CP_UTF8, 0, p.data(), int(p.size()), &wp[0], int(wp.size())))));
        // only a .bin under %TEMP% or a "dumps" folder (QoL review 2026-12-19: it wrote to any path)
        if (!MemDumpPathOk(wp)) { ReplyText(c, 403, "path must be a .bin under %TEMP% or a dumps folder"); return; }
        std::vector<uint8_t> buf(len, 0);
        size_t got = 0;
        {
            const uintptr_t st = *reinterpret_cast<const uintptr_t*>(game::kStatePtr);
            for (size_t at = 0; st && at < len; at += 4096) {
                const size_t n = std::min<size_t>(4096, len - at);
                if (IsBadReadPtr(reinterpret_cast<const void*>(st + off + at), n)) break;
                memcpy(buf.data() + at, reinterpret_cast<const void*>(st + off + at), n);
                got = at + n;
            }
        }
        FILE* f = nullptr;
        if (_wfopen_s(&f, wp.c_str(), L"wb") || !f) { ReplyText(c, 500, "can't write"); return; }
        fwrite(buf.data(), 1, got, f);
        fclose(f);
        ReplyText(c, 200, std::to_string(got));
        return;
    }
    if (post && (path == "/api/test/focus/1" || path == "/api/test/focus/0")) { testkeys::SetFocus(path.back() == '1'); ReplyText(c, 200, "ok"); return; }
    if (path == "/api/test/keys" && (get || post)) {
        if (get) { ReplyText(c, 200, testkeys::Busy() ? "busy" : "idle"); return; }
        const size_t b1 = body.find('|'), b2 = b1 == std::string::npos ? b1 : body.find('|', b1 + 1);
        if (b2 == std::string::npos) { ReplyText(c, 400, "body: hold|gap|script"); return; }
        std::string err;
        if (!testkeys::Start(body.substr(b2 + 1), atoi(body.c_str()), atoi(body.c_str() + b1 + 1), &err)) { ReplyText(c, err == "busy" ? 409 : 400, err); return; }
        ReplyText(c, 200, "started");
        return;
    }
#endif
    // open tabs: GET /api/tab/ping/<id>, POST /api/tab/bye/<id> (ids: up to 32 letters / digits)
    if ((get && path.rfind("/api/tab/ping/", 0) == 0) || (post && path.rfind("/api/tab/bye/", 0) == 0)) {
        const bool ping = get;
        std::string id = path.substr(ping ? 14 : 13);
        bool okId = !id.empty() && id.size() <= 32;
        for (char ch : id) okId = okId && isalnum(static_cast<unsigned char>(ch));
        if (!okId) { ReplyText(c, 400, "bad id"); return; }
        AcquireSRWLockExclusive(&g_tabLock);
        auto it = std::find_if(g_tabs.begin(), g_tabs.end(), [&](const auto& t) { return t.first == id; });
        if (ping) {
            if (it == g_tabs.end()) g_tabs.push_back({id, GetTickCount()}); else it->second = GetTickCount();
            g_tabSeen = true;
        } else if (it != g_tabs.end()) {
            g_tabs.erase(it);
        }
        ReleaseSRWLockExclusive(&g_tabLock);
        ReplyText(c, 200, "ok");
        return;
    }
    // Custom stages (customstage.h): /api/cstage,/api/cstage/<id>[/<file>], /api/cstage-up|-delfile|-del|-active/...
    if (path.rfind("/api/cstage", 0) == 0) {
        int status = 200;
        std::string out;
        const char* type = "text/plain";
        // (QoL review 2026-12-19) GET /api/cstage/<id>/stage.json = GET /api/cstage/<id>
        const size_t sj = path.size() > 23 ? path.size() - 11 : 0;
        if (get && sj && path.compare(sj, 11, "/stage.json") == 0 && path.rfind("/api/cstage/", 0) == 0 && ValidStageId(path.substr(12, sj - 12))) {
            if (!ReadWholeFile(StagesRoot() + L"\\" + Widen(path.substr(12, sj - 12)) + L"\\stage.json", &out)) { ReplyText(c, 404, "no stage"); return; }
            ReplyText(c, 200, out, "application/json");
            return;
        }
        // (QoL review 2026-12-19) POST /api/cstage/<id>: stage.json written to a temp file + renamed. Anything this
        // scanner doesn't take goes to customstage::Api as before (it answers "not valid json").
        std::vector<JMember> sm;
        if (post && path.rfind("/api/cstage/", 0) == 0 && ValidStageId(path.substr(12)) && Members(body, 0, body.size(), &sm)) {
            const std::string id = path.substr(12);
            const std::wstring dir = StagesRoot() + L"\\" + Widen(id);
            MakeDirs(dir);
            if (!WriteFileAtomic(dir + L"\\stage.json", body)) { ReplyText(c, 500, "write failed"); return; }
#ifndef PARTY_OFFLINE
            // the stage in use reloads (customstage's Touch): its delfile route does that; this file never exists
            customstage::Api(false, true, "/api/cstage-delfile/" + id + "/qol-reload-no-such-file.png", std::string(), &status, &out, &type);
#endif
            ReplyText(c, 200, "ok");
            return;
        }
        // (QoL review 2026-12-19) POST /api/cstage-del/<id>: the folder goes to party_stages\_trash\<id>@<stamp>
        if (post && path.rfind("/api/cstage-del/", 0) == 0) {
            const std::string id = path.substr(16);
            if (!ValidStageId(id)) { ReplyText(c, 400, "bad id"); return; }
            const std::wstring dir = StagesRoot() + L"\\" + Widen(id);
            if (!IsDir(dir)) {   // (as before: nothing there = ok)
#ifndef PARTY_OFFLINE
                if (customstage::MatchStage() == id) customstage::SetMatchStage("");
#endif
                ReplyText(c, 200, "ok");
                return;
            }
            const std::wstring dst = FreshTrashDir(StageTrashRoot(), Widen(id));
            MakeDirs(StageTrashRoot());
            const bool ok = MoveFileExW(dir.c_str(), dst.c_str(), MOVEFILE_WRITE_THROUGH) != 0;
#ifndef PARTY_OFFLINE
            if (ok && customstage::MatchStage() == id) customstage::SetMatchStage("");
#endif
            Logf("editsrv: stage %s %s", id.c_str(), ok ? "moved to the trash" : "NOT deleted (trash move failed, a file in use?)");
            ReplyText(c, ok ? 200 : 500, ok ? "ok" : "can't move it to the trash (a file in use?)");
            return;
        }
        if (customstage::Api(get, post, path, body, &status, &out, &type)) {
            if (get && path == "/api/cstage" && status == 200) out = StageListWithMeta(out);   // + tabs, plays, layers ... (QoL review 2026-12-19)
            Reply(c, status, type, out.data(), out.size());
            return;
        }
    }
    // Trash (QoL review 2026-12-19): GET /api/trash; POST /api/trash-restore/stage/<dir>, /api/trash-restore/skin/<CH>/<dir>,
    // /api/trash-empty (deletes both trash folders for good)
    if (get && path == "/api/trash") { ReplyText(c, 200, TrashJson(), "application/json"); return; }
    if (post && path.rfind("/api/trash-restore/", 0) == 0) { HandleTrashRestore(c, path.substr(19)); return; }
    if (post && path == "/api/trash-empty") {
        const bool ok = DeleteTree(StageTrashRoot()) && DeleteTree(SkinTrashRoot());
        Logf("editsrv: trash emptied%s", ok ? "" : " (some files could not be deleted)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "some files could not be deleted");
        return;
    }
    // Skin rename / duplicate (QoL review 2026-12-19): POST /api/skin-rename/<CH>/<file>, /api/skin-dup/<CH>/<file>,
    // body = the new name -> {"file","name"}; 409 "taken" / "full", 400 empty name
    if (post && path.rfind("/api/skin-rename/", 0) == 0) { HandleSkinRenameDup(c, false, path.substr(17), body); return; }
    if (post && path.rfind("/api/skin-dup/", 0) == 0) { HandleSkinRenameDup(c, true, path.substr(14), body); return; }
    // Global game settings (the editor's "Game settings" page), stored in party.ini next to the DLL:
    //   GET  /api/settings                    -> {"simulCollapse":bool}
    //   POST /api/settings/simulCollapse/1|0  -> [simul] collapse; applies at once (read every frame)
    //   POST /api/settings/simulCollapseDelay/<0..10>, /api/settings/simulCollapseAnim/1|0
    if (get && path == "/api/settings") {
        ReplyText(c, 200, std::string("{\"simulCollapse\":") + (simul::Collapse() ? "true" : "false") +
                  ",\"simulCollapseDelay\":" + std::to_string(simul::CollapseDelay()) +
                  ",\"simulCollapseAnim\":" + (simul::CollapseAnim() ? "true" : "false") +
                  ",\"clashFacing\":" + std::to_string(selgame::ClashFacing()) +
                  ",\"spriteShadows\":" + (shadow::Sprite() ? "true" : "false") +
                  ",\"shadowStyle\":" + std::to_string(shadow::Style()) +
                  ",\"shadowFollow\":" + std::to_string(shadow::Follow()) +
                  ",\"stageFx\":" + (atmos::Fx() ? "true" : "false") +
                  ",\"stageLight\":" + (atmos::Light() ? "true" : "false") +
                  ",\"stageFxStrength\":" + std::to_string(atmos::FxStrength()) +
                  ",\"stageLightStrength\":" + std::to_string(atmos::LightStrength()) +
                  ",\"moveLight\":" + std::to_string(atmos::MoveLight()) +
                  ",\"moveShadows\":" + std::to_string(shadow::MoveShadows()) +
                  ",\"stageFill\":" + (atmos::StageFill() ? "true" : "false") +
                  ",\"stageFxSpace\":" + (atmos::ScreenSpace() ? "1" : "0") +                  ",\"shaders\":" + (shaderfx::Enabled() ? "true" : "false") +
                  ",\"fighterLight\":" + std::to_string(shaderfx::LightMode()) +
                  ",\"normalSmooth\":" + std::to_string(shaderfx::NormalSmooth()) +
                  ",\"rimStyle\":" + std::to_string(shaderfx::RimStyle()) +
                  ",\"hyperBg\":" + std::to_string(hyperbg::ModeSetting()) +
                  ",\"hyperBgClash\":" + std::to_string(hyperbg::ClashModeSetting()) +
                  ",\"hyperBgSolo\":" + std::to_string(hyperbg::SoloModeSetting()) + ",\"hyperBgTeam\":" + std::to_string(hyperbg::TeamModeSetting()) + ",\"hyperPartsTeam\":" + std::to_string(hyperbg::TeamPartsSetting()) +
                  ",\"hyperParts\":" + std::to_string(hyperbg::PartsSetting()) +
                  ",\"hyperPartsClash\":" + std::to_string(hyperbg::ClashPartsSetting()) + ",\"randomPalette\":" + (skins::RandomPaletteSetting() ? "1" : "0") + ",\"teamArrows\":" + (selgame::TeamArrows() ? "1" : "0") + ",\"bossArmorFx\":" + (selgame::ArmorFx() ? "1" : "0") + ",\"songBanner\":" + (music::SongBanner() ? "1" : "0") + ",\"sphereFx\":" + (selfx::Enabled() ? "1" : "0") + TeamColorsJson() +
                  PerfJson() +
                  ",\"vanillaKey\":" + std::to_string(GetPrivateProfileIntW(L"keys", L"vanillaKey", 45,
                      (g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini").c_str())) + "}", "application/json");
        return;
    }
    // POST /api/settings/perf/<noMerge|gpuOverlap|maskUnbind|mrtToggle>/<auto|0|1> -> party.ini [debug] <key>
    // (Advanced / performance, 2026-12-20). auto = the key removed: this platform's default (platdefaults.h). The game
    // reads them again by itself (mask switches every 2 s, the other two every 10 s).
    if (post && path.rfind("/api/settings/perf/", 0) == 0) {
        const std::string rest = path.substr(strlen("/api/settings/perf/"));
        const size_t sl = rest.find('/');
        const std::string key = sl == std::string::npos ? "" : rest.substr(0, sl), val = sl == std::string::npos ? "" : rest.substr(sl + 1);
        const bool keyOk = key == "noMerge" || key == "gpuOverlap" || key == "maskUnbind" || key == "mrtToggle";
        if (!keyOk || (val != "auto" && val != "0" && val != "1")) { ReplyText(c, 400, "bad setting", "text/plain"); return; }
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        const std::wstring wkey(key.begin(), key.end());
        bool ok = WritePrivateProfileStringW(L"debug", wkey.c_str(), val == "auto" ? nullptr : val == "1" ? L"1" : L"0", ini.c_str()) != FALSE;
        Logf("editsrv: setting [debug] %s = %s%s", key.c_str(), val.c_str(), ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // Controls page (e178): GET /api/controls -> {live, players:[{on, pad, held, from: player|controller|game, tab, row[12]}]};
    // POST /api/controls/<1..6>/<12 actions, comma-separated | game> -> party.ini [buttons] P<n>; at once
    if (get && path == "/api/controls") { ReplyText(c, 200, input::ControlsJson(), "application/json"); return; }
    if (post && path.rfind("/api/controls/", 0) == 0) {
        const std::string rest = path.substr(strlen("/api/controls/"));
        const int seat = rest.size() > 2 && rest[0] >= '1' && rest[0] <= '6' && rest[1] == '/' ? rest[0] - '1' : -1;
        const std::string v = seat >= 0 ? rest.substr(2) : "";
        uint32_t row[12] = {};
        const bool good = ParseButtons(v, row);
        const bool reset = v == "game";
        if (seat < 0 || !(reset || good)) { ReplyText(c, 400, "bad buttons", "text/plain"); return; }
        const bool ok = input::SetPlayerLayout(seat, reset ? nullptr : row);
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // Button presets of that page: party.ini [buttonPresets] <n>=<name, URL-encoded>|<12 actions>[;<12 actions> x5] (one player's
    // buttons, or all six). GET /api/control-presets -> one such value a line; POST the same = the whole list.
    if (path == "/api/control-presets" && (get || post)) {
        const std::wstring ini = GameDir() + L"\\party.ini";
        if (get) {
            std::vector<wchar_t> sec(65536);
            const DWORD len = GetPrivateProfileSectionW(L"buttonPresets", sec.data(), DWORD(sec.size()), ini.c_str());
            std::string out;
            for (const wchar_t* s = sec.data(); len && *s; s += wcslen(s) + 1) {
                const wchar_t* eq = wcschr(s, L'=');
                if (!eq) continue;
                std::string line;
                for (const wchar_t* q = eq + 1; *q; q++) line += *q < 128 ? char(*q) : '?';
                if (ButtonPresetOk(line)) out += line + "\n";
            }
            ReplyText(c, 200, out);
            return;
        }
        std::wstring block;
        int n = 0;
        bool good = body.size() < 60000;
        for (size_t at = 0; good && at < body.size();) {
            const size_t e = (std::min)(body.find('\n', at), body.size());
            const std::string line = body.substr(at, e - at);
            at = e + 1;
            if (line.empty()) continue;
            if (++n > 100 || !ButtonPresetOk(line)) { good = false; break; }
            block += std::to_wstring(n) + L"=" + std::wstring(line.begin(), line.end());
            block.push_back(0);
        }
        if (!good) { ReplyText(c, 400, "bad preset list"); return; }
        block.push_back(0);
        const bool ok = (n ? WritePrivateProfileSectionW(L"buttonPresets", block.c_str(), ini.c_str())
                           : WritePrivateProfileStringW(L"buttonPresets", nullptr, nullptr, ini.c_str())) != FALSE;
        Logf("editsrv: %d button presets saved%s", n, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written");
        return;
    }
    // POST /api/settings/vanillaKey/<0..255> -> [keys] vanillaKey: the key that turns the visual extras off / on
    // (Windows key code; 45 = Insert, the default; 0 = no key). The DLL reads it again once a second.
    if (post && path.rfind("/api/settings/vanillaKey/", 0) == 0) {
        const std::string v = path.substr(strlen("/api/settings/vanillaKey/"));
        const int k = v.empty() || v.size() > 3 || v.find_first_not_of("0123456789") != std::string::npos ? -1 : atoi(v.c_str());
        if (k < 0 || k > 255) { ReplyText(c, 400, "bad key", "text/plain"); return; }
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        bool ok = WritePrivateProfileStringW(L"keys", L"vanillaKey", std::to_wstring(k).c_str(), ini.c_str()) != FALSE;
        Logf("editsrv: setting vanillaKey = %d%s", k, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/hyperBg/0|1|2, /api/settings/hyperBgClash/0|1|2, .../hyperBgTeam and .../hyperBgSolo -> [gfx] (hyper background: game blue /
    // player colour / no effect; at once, hyperbg.h)
    for (const char* key : {"hyperBg", "hyperBgClash", "hyperBgTeam", "hyperBgSolo"}) {
        std::string base = std::string("/api/settings/") + key + "/";
        if (!(post && path.size() == base.size() + 1 && path.rfind(base, 0) == 0 && path.back() >= '0' && path.back() <= '2')) continue;
        int mode = path.back() - '0';
        const bool clash = strcmp(key, "hyperBgClash") == 0, team = strcmp(key, "hyperBgTeam") == 0, solo = strcmp(key, "hyperBgSolo") == 0;
        if (solo) hyperbg::SetSoloMode(mode); else if (team) hyperbg::SetTeamMode(mode); else if (clash) hyperbg::SetClashMode(mode); else hyperbg::SetMode(mode);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        wchar_t v[4] = {wchar_t(L'0' + mode), 0};
        bool ok = WritePrivateProfileStringW(L"gfx", solo ? L"hyperBgSolo" : team ? L"hyperBgTeam" : clash ? L"hyperBgClash" : L"hyperBg", v, ini.c_str()) != FALSE;
        Logf("editsrv: setting %s = %d%s", key, mode, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/teamColor/<1|2>/<rrggbb|default> -> [clash] team1Color / team2Color (Team Play arrows and
    // card backgrounds; default = the 1P / 2P player colour; at once)
    if (post && path.rfind("/api/settings/teamColor/", 0) == 0) {
        const std::string rest = path.substr(strlen("/api/settings/teamColor/"));
        const int team = rest.size() >= 3 && (rest[0] == '1' || rest[0] == '2') && rest[1] == '/' ? rest[0] - '1' : -1;
        const std::string v = team >= 0 ? rest.substr(2) : "";
        bool hex = v.size() == 6;
        for (char ch : v) hex = hex && isxdigit(static_cast<unsigned char>(ch));
        if (team < 0 || !(hex || v == "default")) { ReplyText(c, 400, "bad team colour", "text/plain"); return; }
        selgame::SetTeamColor(team, hex ? int(strtol(v.c_str(), nullptr, 16)) : -1);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        std::wstring wv(v.begin(), v.end());
        bool ok = WritePrivateProfileStringW(L"clash", team ? L"team2Color" : L"team1Color", hex ? wv.c_str() : nullptr, ini.c_str()) != FALSE;
        Logf("editsrv: setting team%dColor = %s%s", team + 1, v.c_str(), ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/sphereFx/<0|1> -> [select] sphereFx (Party Edition character select: sphere colours + disco beams)
    if (post && path.rfind("/api/settings/sphereFx/", 0) == 0) {
        const bool on = atoi(path.c_str() + strlen("/api/settings/sphereFx/")) != 0;
        selfx::SetEnabled(on);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        bool ok = WritePrivateProfileStringW(L"select", L"sphereFx", on ? L"1" : L"0", ini.c_str()) != FALSE;
        Logf("editsrv: setting sphereFx = %d%s", on ? 1 : 0, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/songBanner/<0|1> -> [music] songBanner ("NOW PLAYING" banner when a fight's song starts, at once)
    if (post && path.rfind("/api/settings/songBanner/", 0) == 0) {
        const bool on = atoi(path.c_str() + strlen("/api/settings/songBanner/")) != 0;
        music::SetSongBanner(on);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        bool ok = WritePrivateProfileStringW(L"music", L"songBanner", on ? L"1" : L"0", ini.c_str()) != FALSE;
        Logf("editsrv: setting songBanner = %d%s", on ? 1 : 0, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/teamArrows/<0|1> -> [clash] teamArrows (Team Play: arrows over the fighters, at once)
    if (post && path.rfind("/api/settings/teamArrows/", 0) == 0) {
        const bool on = atoi(path.c_str() + strlen("/api/settings/teamArrows/")) != 0;
        selgame::SetTeamArrows(on);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        bool ok = WritePrivateProfileStringW(L"clash", L"teamArrows", on ? L"1" : L"0", ini.c_str()) != FALSE;
        Logf("editsrv: setting teamArrows = %d%s", on ? 1 : 0, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/bossArmorFx/<0|1> -> [clash] bossArmorFx (Boss Clash: the super armor on the boss's sprite, at once)
    if (post && path.rfind("/api/settings/bossArmorFx/", 0) == 0) {
        const bool on = atoi(path.c_str() + strlen("/api/settings/bossArmorFx/")) != 0;
        selgame::SetArmorFx(on);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        bool ok = WritePrivateProfileStringW(L"clash", L"bossArmorFx", on ? L"1" : L"0", ini.c_str()) != FALSE;
        Logf("editsrv: setting bossArmorFx = %d%s", on ? 1 : 0, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/randomPalette/<0|1> -> [select] randomPalette (the "RANDOM COLOURS" skin row, skins.h)
    if (post && path.rfind("/api/settings/randomPalette/", 0) == 0) {
        const bool on = atoi(path.c_str() + strlen("/api/settings/randomPalette/")) != 0;
        skins::SetRandomPalette(on);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        bool ok = WritePrivateProfileStringW(L"select", L"randomPalette", on ? L"1" : L"0", ini.c_str()) != FALSE;
        Logf("editsrv: setting randomPalette = %d%s", on ? 1 : 0, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/hyperParts/<0..15>, /api/settings/hyperPartsClash/<0..15> -> [gfx] (hyper effect pieces on, hyperbg.h Part)
    for (const char* key : {"hyperParts", "hyperPartsClash", "hyperPartsTeam"}) {
        std::string base = std::string("/api/settings/") + key + "/";
        if (!(post && path.rfind(base, 0) == 0 && path.size() > base.size())) continue;
        const int mask = atoi(path.c_str() + base.size()) & hyperbg::kAllParts;
        const bool clash = strcmp(key, "hyperPartsClash") == 0, team = strcmp(key, "hyperPartsTeam") == 0;
        if (team) hyperbg::SetTeamParts(mask); else if (clash) hyperbg::SetClashParts(mask); else hyperbg::SetParts(mask);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        wchar_t v[8];
        swprintf_s(v, L"%d", mask);
        bool ok = WritePrivateProfileStringW(L"gfx", team ? L"hyperPartsTeam" : clash ? L"hyperPartsClash" : L"hyperParts", v, ini.c_str()) != FALSE;
        Logf("editsrv: setting %s = %d%s", key, mask, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/stageFxStrength/<0..200>, /api/settings/stageLightStrength/<0..200> (percent; at once)
    // (and /api/settings/moveLight/<0..200>: the special-move light)
    // (and /api/settings/moveShadows/<0..200>: the secondary shadows from those lights)
    for (const char* key : {"stageFxStrength", "stageLightStrength", "moveLight", "moveShadows"}) {
        std::string base = std::string("/api/settings/") + key + "/";
        if (!(post && path.rfind(base, 0) == 0 && path.size() > base.size())) continue;
        int pct = atoi(path.c_str() + base.size());
        const std::string k = key;
        if (k == "moveLight") atmos::SetMoveLight(pct);
        else if (k == "moveShadows") shadow::SetMoveShadows(pct);
        else if (k == "stageFxStrength") atmos::SetFxStrength(pct);
        else atmos::SetLightStrength(pct);
        int now = k == "moveLight" ? atmos::MoveLight() : k == "moveShadows" ? shadow::MoveShadows()
                : k == "stageFxStrength" ? atmos::FxStrength() : atmos::LightStrength();
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        std::wstring wkey(key, key + strlen(key));
        wchar_t v[16];
        swprintf_s(v, L"%d", now);
        bool ok = WritePrivateProfileStringW(L"gfx", wkey.c_str(), v, ini.c_str()) != FALSE;
        Logf("editsrv: setting %s = %d%s", key, now, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/stageFx/1|0 -> [gfx] stageFx (lava haze / glow / embers), /api/settings/stageLight/1|0
    // -> [gfx] stageLight (the stage's light on the fighters); at once (atmos.cpp)
    // POST /api/settings/stageFxSpace/0|1 -> [gfx] stageFxSpace (smoke / embers: follow the stage / fixed to
    // the screen; at once)
    // POST /api/settings/stageFill/0|1 -> [gfx] stageFill (Hero Clash stage gap fixes; at once)
    if (post && (path == "/api/settings/stageFill/0" || path == "/api/settings/stageFill/1")) {
        bool on = path.back() == '1';
        atmos::SetStageFill(on);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        bool ok = WritePrivateProfileStringW(L"gfx", L"stageFill", on ? L"1" : L"0", ini.c_str()) != FALSE;
        Logf("editsrv: setting stageFill = %d%s", on ? 1 : 0, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    if (post && (path == "/api/settings/stageFxSpace/0" || path == "/api/settings/stageFxSpace/1")) {
        bool screen = path.back() == '1';
        atmos::SetScreenSpace(screen);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        bool ok = WritePrivateProfileStringW(L"gfx", L"stageFxSpace", screen ? L"1" : L"0", ini.c_str()) != FALSE;
        Logf("editsrv: setting stageFxSpace = %d%s", screen ? 1 : 0, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/fighterLight/0|1|2 -> [gfx] fighterLight (fighter shaders: rim glow / normal maps / normal
    // maps + rim glow; at once)
    if (post && (path == "/api/settings/fighterLight/0" || path == "/api/settings/fighterLight/1" ||
                 path == "/api/settings/fighterLight/2")) {
        int mode = path.back() - '0';
        shaderfx::SetLightMode(mode);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        const wchar_t* val = mode == 2 ? L"2" : mode ? L"1" : L"0";
        bool ok = WritePrivateProfileStringW(L"gfx", L"fighterLight", val, ini.c_str()) != FALSE;
        Logf("editsrv: setting fighterLight = %d%s", mode, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/rimStyle/1|0 -> [gfx] rimStyle (rim glow: bold / classic; at once)
    if (post && (path == "/api/settings/rimStyle/0" || path == "/api/settings/rimStyle/1")) {
        int style = path.back() - '0';
        shaderfx::SetRimStyle(style);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        bool ok = WritePrivateProfileStringW(L"gfx", L"rimStyle", style ? L"1" : L"0", ini.c_str()) != FALSE;
        Logf("editsrv: setting rimStyle = %d%s", style, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/normalSmooth/<0..100> -> [gfx] normalSmooth (normal-map smoothing; at once)
    if (post && path.rfind("/api/settings/normalSmooth/", 0) == 0) {
        shaderfx::SetNormalSmooth(atoi(path.c_str() + strlen("/api/settings/normalSmooth/")));
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        wchar_t v[16];
        swprintf_s(v, L"%d", shaderfx::NormalSmooth());
        bool ok = WritePrivateProfileStringW(L"gfx", L"normalSmooth", v, ini.c_str()) != FALSE;
        Logf("editsrv: setting normalSmooth = %d%s", shaderfx::NormalSmooth(), ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/shaderDebug/0|1|2|3 -> debug view of the fighter shader (not saved; testing)
    if (post && path.rfind("/api/settings/shaderDebug/", 0) == 0) {
        const int dv = atoi(path.c_str() + strlen("/api/settings/shaderDebug/"));
        if (dv == 99) shaderfx::RequestTrace();   // 99: log the next frame's draws (as Ctrl+F7)
        else shaderfx::SetDebug(dv);
        ReplyText(c, 200, "ok", "text/plain");
        return;
    }
    // POST /api/settings/shaders/1|0 -> [gfx] shaders (in-game shaders for the fighters, shaderfx.cpp)
    for (const char* key : {"stageFx", "stageLight", "shaders"}) {
        std::string base = std::string("/api/settings/") + key + "/";
        if (!(post && (path == base + "1" || path == base + "0"))) continue;
        bool on = path.back() == '1';
        if (strcmp(key, "shaders") == 0) shaderfx::SetEnabled(on);
        else if (key[5] == 'F') atmos::SetFx(on);
        else atmos::SetLight(on);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        std::wstring wkey(key, key + strlen(key));
        bool ok = WritePrivateProfileStringW(L"gfx", wkey.c_str(), on ? L"1" : L"0", ini.c_str()) != FALSE;
        Logf("editsrv: setting %s = %d%s", key, on ? 1 : 0, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/shadowFollow/0|1|2 -> [gfx] shadowFollow (river raft / glacier: fixed light / the sun
    // turns with the stage / turns but kept behind the fighters; at once)
    if (post && path.size() == strlen("/api/settings/shadowFollow/0") && path.rfind("/api/settings/shadowFollow/", 0) == 0 &&
        path.back() >= '0' && path.back() <= '2') {
        int mode = path.back() - '0';
        shadow::SetFollow(mode);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        wchar_t v[4] = {wchar_t(L'0' + mode), 0};
        bool ok = WritePrivateProfileStringW(L"gfx", L"shadowFollow", v, ini.c_str()) != FALSE;
        Logf("editsrv: setting shadow follow = %d%s", mode, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/shadowStyle/0|1|2 -> [gfx] shadows (the game's round shadows / flat sprite shadows /
    // sprite shadows projected on the stage; at once). Old form /api/settings/spriteShadows/1|0 = 2 / 0.
    bool styleSet = post && path.size() == strlen("/api/settings/shadowStyle/0") &&
                    path.rfind("/api/settings/shadowStyle/", 0) == 0 && path.back() >= '0' && path.back() <= '2';
    bool oldSet = post && (path == "/api/settings/spriteShadows/1" || path == "/api/settings/spriteShadows/0");
    if (styleSet || oldSet) {
        int style = styleSet ? path.back() - '0' : path.back() == '1' ? 2 : 0;
        shadow::SetStyle(style);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        wchar_t v[4] = {wchar_t(L'0' + style), 0};
        bool ok = WritePrivateProfileStringW(L"gfx", L"shadows", v, ini.c_str()) != FALSE;
        Logf("editsrv: setting shadow style = %d%s", style, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // POST /api/settings/clashFacing/<0|1|2> -> [clash] facing (Hero Clash turning: stick / automatic / both)
    if (post && path.rfind("/api/settings/clashFacing/", 0) == 0) {
        selgame::SetClashFacing(atoi(path.c_str() + strlen("/api/settings/clashFacing/")));
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        wchar_t v[16];
        swprintf_s(v, L"%d", selgame::ClashFacing());
        bool ok = WritePrivateProfileStringW(L"clash", L"facing", v, ini.c_str()) != FALSE;
        Logf("editsrv: setting Hero Clash facing = %d", selgame::ClashFacing());
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    if (post && path.rfind("/api/settings/simulCollapseDelay/", 0) == 0) {
        int sec = atoi(path.c_str() + strlen("/api/settings/simulCollapseDelay/"));
        simul::SetCollapseDelay(sec);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        wchar_t v[16];
        swprintf_s(v, L"%d", simul::CollapseDelay());
        bool ok = WritePrivateProfileStringW(L"simul", L"collapseDelay", v, ini.c_str()) != FALSE;
        Logf("editsrv: setting simultaneous collapse delay = %d s", simul::CollapseDelay());
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    if (post && (path == "/api/settings/simulCollapseAnim/1" || path == "/api/settings/simulCollapseAnim/0")) {
        bool on = path.back() == '1';
        simul::SetCollapseAnim(on);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        bool ok = WritePrivateProfileStringW(L"simul", L"collapseAnim", on ? L"1" : L"0", ini.c_str()) != FALSE;
        Logf("editsrv: setting simultaneous collapse animation = %d", on ? 1 : 0);
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    if (post && (path == "/api/settings/simulCollapse/1" || path == "/api/settings/simulCollapse/0")) {
        bool on = path.back() == '1';
        simul::SetCollapse(on);
        std::wstring ini = g_editorDir.substr(0, g_editorDir.find_last_of(L"\\/")) + L"\\party.ini";
        bool ok = WritePrivateProfileStringW(L"simul", L"collapse", on ? L"1" : L"0", ini.c_str()) != FALSE;
        Logf("editsrv: setting simultaneous collapse = %d%s", on ? 1 : 0, ok ? "" : " (party.ini not written)");
        ReplyText(c, ok ? 200 : 500, ok ? "ok" : "party.ini not written", "text/plain");
        return;
    }
    // Character presets (presets.h; <game>\party_presets.json):
    //   GET  /api/presets  -> the whole document (normalised; an empty one if there is no file)
    //   POST /api/presets  -> body = the whole document (validated; invalid entries are dropped)
    //   (QoL review 2026-12-19) both answer with "X-Presets-Version: <file time>-<size>" ("0" = no file); a POST with
    //   "X-Presets-Base: <version>" that isn't the file's version now -> 409 "changed", nothing written
    if (get && path == "/api/presets") {
        const std::string v = PresetsVersion(), j = presets::ReadJson();   // (version first: a write in between only gives a needless 409)
        Reply(c, 200, "application/json", j.data(), j.size(), "no-store", "X-Presets-Version: " + v + "\r\n");
        return;
    }
    if (post && path == "/api/presets") {
        std::string err;
        if (body.size() > 1024 * 1024) { ReplyText(c, 400, "too big"); return; }
        const std::string base = HeaderVal(headers, "x-presets-base"), now = PresetsVersion();
        if (!base.empty() && base != now) {
            const std::string t = "changed";
            Reply(c, 409, "text/plain", t.data(), t.size(), "no-store", "X-Presets-Version: " + now + "\r\n");
            return;
        }
        bool ok = presets::WriteJson(body, &err);
        const std::string t = ok ? "ok" : err;
        Reply(c, ok ? 200 : 400, "text/plain", t.data(), t.size(), "no-store", "X-Presets-Version: " + PresetsVersion() + "\r\n");
        return;
    }
    // Effect colours (fxcolors.h; <game>\party_fxcolors.json): GET /api/fxcolors -> {"defaults":{..},"user":{..}};
    // POST /api/fxcolors -> body {"user":{"1C":[8 masks],...}} (the whole user map); applied at once.
    if (get && path == "/api/fxcolors") {
        ReplyText(c, 200, fxcolors::ReadJson(), "application/json");
        return;
    }
    if (post && path == "/api/fxcolors") {
        std::string err;
        if (body.size() > 256 * 1024) { ReplyText(c, 400, "too big"); return; }
        bool ok = fxcolors::WriteJson(body, &err);
        ReplyText(c, ok ? 200 : 400, ok ? "ok" : err);
        return;
    }
    // Per-stage settings (stagecfg.h; party.ini [stageXX]): GET /api/stagecfg -> overrides + defaults;
    // POST /api/stagecfg/<XX>/<key>/<value> (value -1 = back to global / default); applied at once.
    if (get && path == "/api/stagecfg") {
        ReplyText(c, 200, stagecfg::Json(), "application/json");
        return;
    }
    if (post && path.rfind("/api/stagecfg/", 0) == 0) {
        std::string rest = path.substr(strlen("/api/stagecfg/"));
        size_t a = rest.find('/'), b = a == std::string::npos ? a : rest.find('/', a + 1);
        bool ok = false;
        if (a != std::string::npos && b != std::string::npos) {
            int stage = (int)strtol(rest.substr(0, a).c_str(), nullptr, 16);
            std::string key = rest.substr(a + 1, b - a - 1);
            int value = atoi(rest.c_str() + b + 1);
            ok = stagecfg::Set(stage, key.c_str(), value);
        }
        ReplyText(c, ok ? 200 : 400, ok ? "ok" : "bad stage setting", "text/plain");
        return;
    }
    // Stage lights (stagelight.h; <game>\party_lights.json): GET /api/lights -> every stage's lights (defaults or
    // the player's) + "custom" (stages the player changed); POST /api/lights -> body {"stages":{"08":[...]}} = TheSplitScreenGuy's
    // stages (any not listed go back to their defaults); applied at once.
    if (get && path == "/api/lights") {
        ReplyText(c, 200, stagelight::ReadJson(), "application/json");
        return;
    }
    if (post && path == "/api/lights") {
        std::string err;
        if (body.size() > 256 * 1024) { ReplyText(c, 400, "too big"); return; }
        bool ok = stagelight::WriteJson(body, &err);
        ReplyText(c, ok ? 200 : 400, ok ? "ok" : err);
        return;
    }
    // Stage thumbnails for the editor's Stage lights page: GET /api/stagethumb/<hex id> -> <game>\party_stages\stage_XX.bmp
    if (get && path.rfind("/api/stagethumb/", 0) == 0 && path.size() == strlen("/api/stagethumb/") + 2) {
        std::wstring p = GameDir() + L"\\party_stages\\stage_" + Widen(path.substr(path.size() - 2)) + L".bmp";
        FILE* f = nullptr;
        std::string data;
        if (_wfopen_s(&f, p.c_str(), L"rb") == 0 && f) {
            char b[8192];
            size_t n;
            while ((n = fread(b, 1, sizeof(b), f)) > 0) data.append(b, n);
            fclose(f);
        }
        if (data.empty()) ReplyText(c, 404, "no thumbnail");
        else Reply(c, 200, "image/bmp", data.data(), data.size());
        return;
    }
    // Mute the game while working in the editor: GET /api/mute -> {"muted":bool,"ok":bool}; POST /api/mute/1|0.
    if (get && path == "/api/mute") {
        bool m = gamemute::Get();
        ReplyText(c, 200, std::string("{\"muted\":") + (m ? "true" : "false") + "}", "application/json");
        return;
    }
    if (post && (path == "/api/mute/1" || path == "/api/mute/0")) {
        bool on = path.back() == '1';
        bool ok = gamemute::Set(on);
        Logf("editsrv: game %s%s", on ? "muted" : "unmuted", ok ? "" : " (no audio session found)");
        ReplyText(c, ok ? 200 : 404, ok ? "ok" : "no audio session", "text/plain");
        return;
    }
    if (get && path == "/api/chars") {
        std::string j = "[";
        for (int ch = 0; ch < 0x3B; ch++) {
            bool ok = CharFileSize(0xD1 + ch) > 0x40 && CharFileSize(0x10C + ch) > 0x400;
            char e[160];
            snprintf(e, sizeof(e), "%s{\"id\":%d,\"name\":\"%s\",\"data\":%d,\"anim\":%d,\"ok\":%s}", ch ? "," : "", ch,
                     sprdata::CharName(ch), 0xD1 + ch, 0x10C + ch, ok ? "true" : "false");
            j += e;
        }
        j += "]";
        ReplyText(c, 200, j, "application/json");
        return;
    }
    // Hit / hurt box edits of a character (boxedit.h): GET -> its edits.json ("{}" = none), POST body = the new one
    // ("{}" = back to the game's boxes). The game uses them from the next match on.
    if ((get || post) && path.rfind("/api/boxes/", 0) == 0) {
        int ch = int(strtol(path.c_str() + 11, nullptr, 16));
        if (ch < 0 || ch > 0x3A) { ReplyText(c, 400, "bad character"); return; }
        wchar_t sub[16];
        swprintf_s(sub, L"\\%02X", ch);
        const std::wstring dir = g_paletteDir + sub + L"\\boxes", file = dir + L"\\edits.json";
        if (get) {
            std::string j;
            if (!ReadWholeFile(file, &j) || j.empty()) j = "{}";
            ReplyText(c, 200, j, "application/json");
            return;
        }
        if (body.empty() || body.size() > 4 * 1024 * 1024 || body[0] != '{') { ReplyText(c, 400, "bad body"); return; }
        if (body == "{}") {
            DeleteFileW(file.c_str());
            Logf("editor: box edits of %02X removed", ch);
        } else {
            CreateDirectoryW(g_paletteDir.c_str(), nullptr);
            CreateDirectoryW((g_paletteDir + sub).c_str(), nullptr);
            CreateDirectoryW(dir.c_str(), nullptr);
            if (!WriteFileAtomic(file, body)) { ReplyText(c, 500, "can't write"); return; }
            Logf("editor: saved box edits of %02X (%zu bytes)", ch, body.size());
        }
#ifndef PARTY_OFFLINE
        boxedit::Reload(ch);
#endif
        ReplyText(c, 200, "ok");
        return;
    }
    if (get && path.rfind("/api/file/", 0) == 0) {
        int id = atoi(path.c_str() + 10);
        std::vector<uint8_t> d;
        // Per-character files only (all read-only): screen art 0x03+c (life-bar icons + name plate, select
        // banner art, VERSUS hexagon), winner portraits 0x99+c, data 0xD1+c, animations 0x10C+c, box
        // records 0x147+c, box shapes 0x182+c, attack data 0x1BD+c, and the other per-character files up
        // to 0x31E.
        bool artFile = (id >= 0x03 && id <= 0x3D) || (id >= 0x99 && id <= 0xD0);
        if ((!artFile && (id < 0xD1 || id > 0x31E)) || !CharFileBytes(id, &d)) { ReplyText(c, 404, "no file"); return; }
        // the browser keeps them: ETag = a hash of the bytes (QoL review 2026-12-19)
        unsigned long long hsh = 1469598103934665603ull;
        for (uint8_t b : d) { hsh ^= b; hsh *= 1099511628211ull; }
        char et[48];
        snprintf(et, sizeof(et), "\"f%x-%zx-%016llx\"", unsigned(id), d.size(), hsh);
        if (EtagMatches(headers, et)) { ReplyNotModified(c, et); return; }
        Reply(c, 200, "application/octet-stream", d.data(), d.size(), "no-cache", std::string("ETag: ") + et + "\r\n");
        return;
    }
    if (get && path == "/api/sounds") {   // MvC2 sound entries of game_5s.arc (zlib data via /api/sound/<i>)
        if (!LoadSoundIndex()) { ReplyText(c, 404, "no game_5s.arc"); return; }
        std::string j = "[";
        for (const auto& e : g_sndEntries) {
            std::string n;
            for (char ch : e.name) { if (ch == '\\') n += "\\\\"; else if (ch == '"') n += "\\\""; else n += ch; }
            char meta[96];
            snprintf(meta, sizeof(meta), "\",\"type\":%u,\"csize\":%u,\"size\":%u}", e.type, e.csize, e.size);
            j += (j.size() > 1 ? ",{\"i\":" : "{\"i\":") + std::to_string(e.index) + ",\"name\":\"" + n + meta;
        }
        j += "]";
        ReplyText(c, 200, j, "application/json");
        return;
    }
    if (get && path.rfind("/api/sound/", 0) == 0) {
        std::string d;
        if (!SoundEntryBytes(atoi(path.c_str() + 11), &d)) { ReplyText(c, 404, "no sound"); return; }
        Reply(c, 200, "application/octet-stream", d.data(), d.size());
        return;
    }
    // Game music (editor Music page, music.h): MvC2's tracks + custom ones in <game>\party_music.
    //   GET  /api/music                    -> {"vanilla":[{"file","name"}...],"custom":[{"id","name","gain","bytes"}...]}
    //   GET  /api/music/vanilla/<file>     -> the .sngw (Ogg Vorbis) for preview
    //   GET  /api/music/custom/<id>        -> the wav
    //   POST /api/music-up/<id>/<offset>   -> body = a piece of the wav (offset 0 starts the file; <= 4 MB each)
    //   POST /api/music-meta/<id>          -> body "gain|name": adds / updates the track in tracks.txt
    //   POST /api/music-del/<id>           -> removes the wav and its line
    //   GET  /api/music-fav                -> {"songs": "a|b|..."} favourite songs;  POST (body "a|b|...") saves them
    //   GET  /api/dangerroom  -> {"ini": party_stages\dangerroom.ini, "fav": favorites.ini, "tracks": [{file, name, game}]}
    //   POST /api/dangerroom  (body: the whole dangerroom.ini) -> saved (Danger Room screens, drset.h; TheSplitScreenGuy 2026-12-17)
    if (path == "/api/dangerroom-presets" && (get || post)) { HandleDrPresets(c, headers, body, post); return; }
    if (path == "/api/dangerroom") {
        const std::wstring ini = GameDir() + L"\\party_stages\\dangerroom.ini";
        if (post) {
            bool ok = body.size() < 512 * 1024;
            for (unsigned char ch : body) ok = ok && (ch == '\r' || ch == '\n' || ch == '\t' || (ch >= 32 && ch < 127));
            if (!ok) { ReplyText(c, 400, "bad settings", "text/plain"); return; }
            CreateDirectoryW((GameDir() + L"\\party_stages").c_str(), nullptr);
            ok = WriteFileAtomic(ini, body);
            Logf("editsrv: Danger Room settings saved (%zu bytes)%s", body.size(), ok ? "" : " - FAILED");
            ReplyText(c, ok ? 200 : 500, ok ? "ok" : "not written", "text/plain");
            return;
        }
        std::string iniText, fav;
        ReadWholeFile(ini, &iniText);
        ReadWholeFile(GameDir() + L"\\party_stages\\favorites.ini", &fav);
        std::string songFav;   // party_music\favorites.ini (favourite songs: the MUSIC page's "favourite songs only")
        ReadWholeFile(GameDir() + L"\\party_music\\favorites.ini", &songFav);
        std::string j = "{\"ini\":\"" + JsonEscText(iniText) + "\",\"fav\":\"" + JsonEscText(fav) + "\",\"songfav\":\"" + JsonEscText(songFav) + "\",\"tracks\":[";
        bool first = true;
        auto add = [&](const std::string& file, const std::string& name, const char* game) {
            j += std::string(first ? "" : ",") + "{\"file\":\"" + JsonEsc(file) + "\",\"name\":\"" + JsonEsc(name) + "\",\"game\":\"" + game + "\"}";
            first = false;
        };
        for (const auto& t : music::TracksCopy()) if (!t.custom && !t.game) add(t.file, t.name, "MVC2");
        for (const CollSong& s : kCollSongs) add(s.path, s.name, kCollGame[s.tab]);
        for (const auto& l : ReadMusicIndex()) {
            std::string up = l.name;
            for (auto& ch : up) ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
            add(l.id, up, "CUSTOM");
        }
        ReplyText(c, 200, j + "]}", "application/json");
        return;
    }
    if (path == "/api/music" || path.rfind("/api/music/", 0) == 0 || path.rfind("/api/music-", 0) == 0) {
        HandleMusic(c, path, body, get, post);
        return;
    }
    // Per-skin sound replacements: <paletteDir>\<CH>\sounds\<skin file>\<NN>.wav
    //   GET  /api/sndrep/<CH>/<skin>       -> JSON [NN, ...]
    //   GET  /api/sndrep/<CH>/<skin>/<NN>  -> the wav
    //   POST /api/sndrep/<CH>/<skin>/<NN>  -> body = wav (16-bit PCM, made by the editor)
    //   POST /api/sndrep-del/<CH>/<skin>/<NN>
    if (path.rfind("/api/sndrep/", 0) == 0 || path.rfind("/api/sndrep-del/", 0) == 0) {
        bool del = path.rfind("/api/sndrep-del/", 0) == 0;
        std::string rest = path.substr(del ? 16 : 12), parts[3];
        int np = 0;
        for (size_t a = 0; np < 3;) { size_t b = rest.find('/', a); parts[np++] = rest.substr(a, b == std::string::npos ? std::string::npos : b - a); if (b == std::string::npos) break; a = b + 1; }
        bool chOk = parts[0].size() == 2 && isxdigit(static_cast<unsigned char>(parts[0][0])) && isxdigit(static_cast<unsigned char>(parts[0][1]));
        int nn = np == 3 ? atoi(parts[2].c_str()) : -1;
        if (!chOk || !SafeName(parts[1]) || (np == 3 && (parts[2].empty() || nn < 0 || nn > 99))) { ReplyText(c, 400, "bad path"); return; }
        std::string chUp = parts[0];
        for (auto& ch : chUp) ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
        std::wstring dir = g_paletteDir + L"\\" + Widen(chUp) + L"\\sounds\\" + Widen(parts[1]);
        wchar_t nm[16];
        swprintf_s(nm, L"\\%02d.wav", nn);
        if (get && np == 2) {
            std::string j = "[";
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW((dir + L"\\*.wav").c_str(), &fd);
            if (h != INVALID_HANDLE_VALUE) {
                do { int v = _wtoi(fd.cFileName); if (v >= 0 && v <= 99 && iswdigit(fd.cFileName[0])) j += (j.size() > 1 ? "," : "") + std::to_string(v); } while (FindNextFileW(h, &fd));
                FindClose(h);
            }
            ReplyText(c, 200, j + "]", "application/json");
            return;
        }
        if (get && np == 3) {
            std::string d;
            if (!ReadWholeFile(dir + nm, &d)) { ReplyText(c, 404, "none"); return; }
            Reply(c, 200, "audio/wav", d.data(), d.size());
            return;
        }
        if (post && np == 3 && del) {
            DeleteFileW((dir + nm).c_str());
            sndrep::Invalidate();
            ReplyText(c, 200, "ok");
            return;
        }
        if (post && np == 3) {
            if (body.size() < 44 || body.compare(0, 4, "RIFF") || body.compare(8, 4, "WAVE")) { ReplyText(c, 400, "not a wav"); return; }
            std::wstring chDir = g_paletteDir + L"\\" + Widen(chUp);
            CreateDirectoryW(g_paletteDir.c_str(), nullptr);
            CreateDirectoryW(chDir.c_str(), nullptr);
            CreateDirectoryW((chDir + L"\\sounds").c_str(), nullptr);
            CreateDirectoryW(dir.c_str(), nullptr);
            if (!WriteFileAtomic(dir + nm, body)) { ReplyText(c, 500, "write failed"); return; }
            sndrep::Invalidate();
            Logf("editsrv: sound %s/%s/%02d saved (%zu bytes)", chUp.c_str(), parts[1].c_str(), nn, body.size());
            ReplyText(c, 200, "ok");
            return;
        }
        ReplyText(c, 405, "method");
        return;
    }
    // Per-skin art replacements: <paletteDir>\<CH>\art\<skin file>\<kind>.bin, kind = versus / winner / icon
    // ("PART", u16 w, u16 h, RGBA8 top-down; made by the editor at the texture's size).
    //   GET  /api/artrep/<CH>/<skin>         -> JSON ["versus", ...]
    //   GET  /api/artrep/<CH>/<skin>/<kind>  -> the file
    //   POST /api/artrep/<CH>/<skin>/<kind>  -> body = the file
    //   POST /api/artrep-del/<CH>/<skin>/<kind>
    if (path.rfind("/api/artrep/", 0) == 0 || path.rfind("/api/artrep-del/", 0) == 0) {
        bool del = path.rfind("/api/artrep-del/", 0) == 0;
        std::string rest = path.substr(del ? 16 : 12), parts[3];
        int np = 0;
        for (size_t a = 0; np < 3;) { size_t b = rest.find('/', a); parts[np++] = rest.substr(a, b == std::string::npos ? std::string::npos : b - a); if (b == std::string::npos) break; a = b + 1; }
        bool chOk = parts[0].size() == 2 && isxdigit(static_cast<unsigned char>(parts[0][0])) && isxdigit(static_cast<unsigned char>(parts[0][1]));
        int kw = 0, kh = 0;
        if (!chOk || !SafeName(parts[1]) || (np == 3 && !artrep::KindOk(parts[2], &kw, &kh))) { ReplyText(c, 400, "bad path"); return; }
        std::string chUp = parts[0];
        for (auto& ch : chUp) ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
        std::wstring dir = g_paletteDir + L"\\" + Widen(chUp) + L"\\art\\" + Widen(parts[1]);
        std::wstring file = np == 3 ? dir + L"\\" + Widen(parts[2]) + L".bin" : std::wstring();
        if (get && np == 2) {
            std::string j = "[";
            for (const char* k : {"versus", "winner", "icon", "card"})
                if (GetFileAttributesW((dir + L"\\" + Widen(k) + L".bin").c_str()) != INVALID_FILE_ATTRIBUTES)
                    j += std::string(j.size() > 1 ? "," : "") + "\"" + k + "\"";
            ReplyText(c, 200, j + "]", "application/json");
            return;
        }
        if (get && np == 3) {
            std::string d;
            if (!ReadWholeFile(file, &d)) { ReplyText(c, 404, "none"); return; }
            Reply(c, 200, "application/octet-stream", d.data(), d.size());
            return;
        }
        if (post && np == 3 && del) {
            DeleteFileW(file.c_str());
            artrep::Invalidate();
            ReplyText(c, 200, "ok");
            return;
        }
        if (post && np == 3) {
            if (body.size() != 8 + size_t(kw) * kh * 4 || body.compare(0, 4, "PART")) { ReplyText(c, 400, "wrong size"); return; }
            std::wstring chDir = g_paletteDir + L"\\" + Widen(chUp);
            CreateDirectoryW(g_paletteDir.c_str(), nullptr);
            CreateDirectoryW(chDir.c_str(), nullptr);
            CreateDirectoryW((chDir + L"\\art").c_str(), nullptr);
            CreateDirectoryW(dir.c_str(), nullptr);
            if (!WriteFileAtomic(file, body)) { ReplyText(c, 500, "write failed"); return; }
            artrep::Invalidate();
            Logf("editsrv: art %s/%s/%s saved", chUp.c_str(), parts[1].c_str(), parts[2].c_str());
            ReplyText(c, 200, "ok");
            return;
        }
        ReplyText(c, 405, "method");
        return;
    }
    if (get && path == "/api/tiles") {
        static uint8_t out[2 * 8 * 512];
        if (!CharTileTables(out)) { ReplyText(c, 500, "no tables"); return; }
        Reply(c, 200, "application/octet-stream", out, sizeof(out));
        return;
    }
    // Named palettes (read-only, shipped with the mod): <paletteDir>\named\<CH>\*.json as one JSON array.
    if (get && path.rfind("/api/named/", 0) == 0) {
        int ch = strtol(path.c_str() + 11, nullptr, 16);
        if (ch < 0 || ch > 0x3A) { ReplyText(c, 400, "bad character"); return; }
        wchar_t chDir[8];
        swprintf_s(chDir, L"%02X", ch);
        std::wstring dir = g_paletteDir + L"\\named\\" + chDir;
        std::string j = "[";
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*.json").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                std::string content;
                if (ReadWholeFile(dir + L"\\" + fd.cFileName, &content) && !content.empty() && content[0] == '{') {
                    if (j.size() > 1) j += ",";
                    j += content;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        ReplyText(c, 200, j + "]", "application/json");
        return;
    }
    if (path.rfind("/api/palettes/", 0) == 0 || path.rfind("/api/delete/", 0) == 0) {
        bool del = path.rfind("/api/delete/", 0) == 0;
        std::string rest = path.substr(del ? 12 : 14);
        size_t slash = rest.find('/');
        int ch = strtol(rest.substr(0, slash).c_str(), nullptr, 16);
        if (ch < 0 || ch > 0x3A) { ReplyText(c, 400, "bad character"); return; }
        wchar_t chDir[8];
        swprintf_s(chDir, L"%02X", ch);
        std::wstring dir = g_paletteDir + L"\\" + chDir;
        if (get && slash == std::string::npos) {
            std::string j = "[";
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW((dir + L"\\*.json").c_str(), &fd);
            bool first = true;
            if (h != INVALID_HANDLE_VALUE) {
                do {
                    std::string content;
                    if (ReadWholeFile(dir + L"\\" + fd.cFileName, &content) && !content.empty()) {
                        if (!first) j += ",";
                        j += content;
                        first = false;
                    }
                } while (FindNextFileW(h, &fd));
                FindClose(h);
            }
            j += "]";
            ReplyText(c, 200, j, "application/json");
            return;
        }
        if (post && slash != std::string::npos) {
            std::string name = rest.substr(slash + 1);
            if (!SafeName(name)) { ReplyText(c, 400, "bad name"); return; }
            std::wstring file = dir + L"\\" + Widen(name) + L".json";
            skins::Invalidate(ch);
            if (del) {   // to party_palettes\_trash\<CH>\<file>@<stamp> with its sounds / art (QoL review 2026-12-19)
                if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) { ReplyText(c, 404, "ok"); return; }
                const bool ok = TrashSkin(ch, name);
                sndrep::Invalidate();
                artrep::Invalidate();
                ReplyText(c, ok ? 200 : 500, ok ? "ok" : "can't move it to the trash");
                Logf("editor: palette %02X/%s %s", ch, name.c_str(), ok ? "moved to the trash" : "NOT deleted (trash move failed)");
                return;
            }
            if (body.empty() || body.size() > 4 * 1024 * 1024 || body[0] != '{') { ReplyText(c, 400, "bad body"); return; }
            CreateDirectoryW(g_paletteDir.c_str(), nullptr);
            CreateDirectoryW(dir.c_str(), nullptr);
            if (!WriteFileAtomic(file, body)) { ReplyText(c, 500, "can't write"); return; }
            skins::Invalidate(ch);
            Logf("editor: saved palette %02X/%s (%zu bytes)", ch, name.c_str(), body.size());
            ReplyText(c, 200, "ok");
            return;
        }
        ReplyText(c, 400, "bad request");
        return;
    }
    if (get) {
        std::string rel = path == "/" ? "index.html" : path.substr(1);
        if (rel.find("..") != std::string::npos || rel.find('\\') != std::string::npos) { ReplyText(c, 404, "no"); return; }
        // ETag = size + last write time; the browser asks again each time and gets 304 when unchanged (QoL review 2026-12-19)
        const std::wstring fp = g_editorDir + L"\\" + Widen(rel);
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (!GetFileAttributesExW(fp.c_str(), GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) { ReplyText(c, 404, "not found"); return; }
        char et[64];
        snprintf(et, sizeof(et), "\"%llx-%llx\"", (unsigned long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow,
                 (unsigned long long)fa.ftLastWriteTime.dwHighDateTime << 32 | fa.ftLastWriteTime.dwLowDateTime);
        if (EtagMatches(headers, et)) { ReplyNotModified(c, et); return; }
        std::string content;
        if (!ReadWholeFile(fp, &content)) { ReplyText(c, 404, "not found"); return; }
        const char* type = "application/octet-stream";
        if (rel.size() > 5 && rel.compare(rel.size() - 5, 5, ".html") == 0) type = "text/html; charset=utf-8";
        else if (rel.size() > 3 && rel.compare(rel.size() - 3, 3, ".js") == 0) type = "text/javascript";
        else if (rel.size() > 4 && rel.compare(rel.size() - 4, 4, ".css") == 0) type = "text/css";
        else if (rel.size() > 4 && rel.compare(rel.size() - 4, 4, ".jpg") == 0) type = "image/jpeg";   // the guide's pictures (guide\*.jpg)
        else if (rel.size() > 4 && rel.compare(rel.size() - 4, 4, ".png") == 0) type = "image/png";
        Reply(c, 200, type, content.data(), content.size(), "no-cache", std::string("ETag: ") + et + "\r\n");
        return;
    }
    ReplyText(c, 404, "not found");
}

// POST /api/restore: the body (a backup zip, up to ~2 GB) goes to a temp file first, then RestoreZip under the locks
// (QoL review 2026-12-19). -> {"restored":n,"saved":"party_backup_before_restore\\<stamp>","skipped":n,"failed":n}
void HandleRestore(SOCKET c, const std::string& req, size_t hdrEnd, unsigned long long cl) {
    constexpr unsigned long long kMax = 2200ull << 20;
    if (cl == 0) { ReplyText(c, 400, "no body"); return; }
    if (cl > kMax) { ReplyText(c, 413, "too big (2 GB at most)"); return; }
    wchar_t tdir[MAX_PATH];
    const DWORD tn = GetTempPathW(MAX_PATH, tdir);
    wchar_t nm[64];
    swprintf_s(nm, L"party_restore_%lu_%lu.zip", GetCurrentProcessId(), GetTickCount());
    const std::wstring tmp = (tn && tn < MAX_PATH ? std::wstring(tdir, tn) : GameDir() + L"\\") + nm;
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") || !f) { ReplyText(c, 500, "can't make a temp file"); return; }
    unsigned long long got = 0;
    bool ok = true;
    if (req.size() > hdrEnd + 4) {
        const size_t k = size_t(std::min<unsigned long long>(req.size() - hdrEnd - 4, cl));
        ok = fwrite(req.data() + hdrEnd + 4, 1, k, f) == k;
        got = k;
    }
    std::vector<char> buf(1u << 16);
    while (ok && got < cl) {
        const int k = recv(c, buf.data(), int(std::min<unsigned long long>(buf.size(), cl - got)), 0);
        if (k <= 0) break;
        ok = fwrite(buf.data(), 1, size_t(k), f) == size_t(k);
        got += unsigned(k);
    }
    ok = fclose(f) == 0 && ok;
    if (!ok || got < cl) {
        DeleteFileW(tmp.c_str());
        ReplyText(c, ok ? 400 : 500, ok ? "upload cut off" : "can't write the temp file");
        return;
    }
    std::string out;
    int status;
    {
        std::lock_guard<std::mutex> bulk(g_bulk);
        std::lock_guard<std::mutex> l(g_lock);
        status = RestoreZip(tmp, &out);
    }
    DeleteFileW(tmp.c_str());
    ReplyText(c, status, out, status == 200 ? "application/json" : "text/plain");
}

// One connection (its own thread): reads the request, then Route under g_lock; the reply goes out after.
void Handle(SOCKET c) {
    // Read headers (and a body up to 4 MB for POST: skins carry pixel edits).
    std::string req;
    char buf[8192];
    size_t hdrEnd = std::string::npos;
    while (hdrEnd == std::string::npos && req.size() < 64 * 1024) {
        int k = recv(c, buf, sizeof(buf), 0);
        if (k <= 0) break;
        req.append(buf, size_t(k));
        hdrEnd = req.find("\r\n\r\n");
    }
    if (hdrEnd == std::string::npos) return;
    std::string line = req.substr(0, req.find("\r\n"));
    char method[8] = {}, pathc[512] = {};
    if (sscanf_s(line.c_str(), "%7s %511s", method, unsigned(sizeof(method)), pathc, unsigned(sizeof(pathc))) != 2) return;
    std::string rawPath = pathc;
    const size_t q = rawPath.find('?');
    const std::string query = q == std::string::npos ? std::string() : rawPath.substr(q + 1);
    rawPath = rawPath.substr(0, q);   // ignore query strings (cache busting etc.)
    std::string path = UrlDecode(rawPath);
    bool get = strcmp(method, "GET") == 0, post = strcmp(method, "POST") == 0;
    // Only answer requests addressed to this server by IP/localhost (blocks DNS-rebinding pages), and
    // require a custom header on writes (a cross-site page can't send one without a CORS preflight,
    // which this server never approves).
    std::string headers = req.substr(0, hdrEnd + 2);
    for (auto& ch : headers) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
    char host1[48], host2[48];
    snprintf(host1, sizeof(host1), "\r\nhost: 127.0.0.1:%d\r\n", PortNow());
    snprintf(host2, sizeof(host2), "\r\nhost: localhost:%d\r\n", PortNow());
    if (headers.find(host1) == std::string::npos && headers.find(host2) == std::string::npos) {
        ReplyText(c, 403, "forbidden");
        return;
    }
    if (post && headers.find("\r\nx-party-editor: 1\r\n") == std::string::npos) { ReplyText(c, 403, "forbidden"); return; }
    const std::string clv = HeaderVal(headers, "content-length");
    const unsigned long long cl = clv.empty() ? 0 : _strtoui64(clv.c_str(), nullptr, 10);
    if (path.empty() || path[0] != '/') { ReplyText(c, 400, "bad request"); return; }
    // another website's page can't read our answers, but it could still make the game do work (a whole backup as an <img>)
    if (path.rfind("/api/", 0) == 0 && headers.find("\r\nsec-fetch-site: cross-site\r\n") != std::string::npos) { ReplyText(c, 403, "forbidden"); return; }
    if (post && path == "/api/restore") { HandleRestore(c, req, hdrEnd, cl); return; }
    if (cl > 5 * 1024 * 1024) { ReplyText(c, 413, "too big"); return; }
    while (req.size() < hdrEnd + 4 + cl && req.size() < 5 * 1024 * 1024) {
        int k = recv(c, buf, sizeof(buf), 0);
        if (k <= 0) break;
        req.append(buf, size_t(k));
    }
    // GET /api/backup?stages=0|1 (QoL review 2026-12-19): streamed, outside g_lock
    if (get && path == "/api/backup") {
        HandleBackup(c, query.find("stages=1") != std::string::npos);
        return;
    }
    // a body cut off (client gone / timed out / over 5 MB) is never handled: it would save half a file (QoL review 2026-12-19)
    if (req.size() < hdrEnd + 4 + cl) { ReplyText(c, cl > 5 * 1024 * 1024 ? 413 : 400, "body cut off"); return; }
    const std::string body = req.substr(hdrEnd + 4);
    std::string out;
    DWORD sto = 20000;   // (a stuck client must not hold g_lock for good)
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sto), sizeof(sto));
    t_out = &out;
    {
        std::lock_guard<std::mutex> l(g_lock);
        Route(c, get, post, path, body, headers);
    }
    t_out = nullptr;
    if (!out.empty()) SendAll(c, out.data(), out.size());
}

std::atomic<int> g_conns{0};
void Connection(SOCKET c) {
    DWORD to = 5000;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
    try { Handle(c); } catch (...) { t_out = nullptr; Logf("editor: a request failed (bad request or out of memory)"); }
    shutdown(c, SD_SEND);
    closesocket(c);
    g_conns--;
}

DWORD WINAPI ServerThread(LPVOID) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { g_port = -1; return 0; }
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // local machine only
    SOCKET ls = INVALID_SOCKET;
    // The port may still be held by the offline editor (party_editor.exe), which quits when the game starts:
    // the game keeps trying every 2 s (2026-12-06). party_editor.exe takes the next free one of kPort .. kPort + 10
    // when another program holds kPort (QoL review 2026-12-19).
    int port = kPort;
    for (int tries = 0;; tries++) {
        a.sin_port = htons(u_short(port));
        ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (ls != INVALID_SOCKET && bind(ls, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0 && listen(ls, 16) == 0) break;
        if (ls != INVALID_SOCKET) closesocket(ls);
        ls = INVALID_SOCKET;
        if (g_offline) {
            if (port < kPort + 10) { port++; continue; }
            Logf("editor: can't listen on 127.0.0.1:%d..%d", kPort, kPort + 10);
            g_port = -1;
            return 0;
        }
        if (tries == 0) Logf("editor: port %d busy (the offline editor?) - retrying", kPort);
        Sleep(2000);
    }
    g_port = port;
    Logf("editor: palette editor at http://127.0.0.1:%d/ (F11 opens it)", port);
    // Each connection on its own thread (QoL review 2026-12-19); the request handlers still run one at a time (g_lock).
    for (;;) {
        SOCKET c = accept(ls, nullptr, nullptr);
        if (c == INVALID_SOCKET) { Sleep(10); continue; }
        if (g_conns.load() >= 64) { closesocket(c); continue; }   // (a runaway client)
        g_conns++;
        try {
            std::thread(Connection, c).detach();
        } catch (...) {
            g_conns--;
            closesocket(c);
        }
    }
}

#ifndef PARTY_OFFLINE
// ---- The offline editor's cache (2026-12-06, TheSplitScreenGuy: "allow people to use the editor when the game is not on"):
// what the editor reads from game memory, copied once to <game>\party_cache\editor - the per-character files the
// editor serves (f_XXX.bin, XXX = file id in hex), the exe's tile-order tables (tiles.bin) and the vanilla music list
// (music.txt, "file|name"); complete.txt (the cache version) is written last. party_editor.exe serves from it.
constexpr const char* kCacheVer = "1";
bool WriteBin(const std::wstring& p, const void* d, size_t n) {
    std::wstring tmp = p + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") || !f) return false;
    bool ok = fwrite(d, 1, n, f) == n;
    fclose(f);
    return ok && MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING);
}
DWORD WINAPI CacheThread(LPVOID) {
    const std::wstring root = GameDir() + L"\\party_cache", dir = root + L"\\editor";
    std::string done;
    if (ReadWholeFile(dir + L"\\complete.txt", &done) && done.rfind(kCacheVer, 0) == 0) return 0;
    for (;;) {   // the file table exists once MvC2 itself runs (not in the collection's menus)
        Sleep(5000);
        bool all = true;
        for (int ch = 0; ch < 0x3B && all; ch++) all = sprdata::FileSize(0xD1 + ch) > 0x40 && sprdata::FileSize(0x10C + ch) > 0x400;
        if (all) break;
    }
    Sleep(2000);
    CreateDirectoryW(root.c_str(), nullptr);
    CreateDirectoryW(dir.c_str(), nullptr);
    int n = 0;
    size_t bytes = 0;
    std::vector<uint8_t> d;
    for (int id = 0x03; id <= 0x31E; id++) {   // what /api/file serves
        if (id > 0x3D && id < 0x99) continue;
        if (!sprdata::FileBytes(id, &d) || d.empty()) continue;
        wchar_t nm[32];
        swprintf_s(nm, L"\\f_%03X.bin", id);
        if (WriteBin(dir + nm, d.data(), d.size())) { n++; bytes += d.size(); }
    }
    static uint8_t tiles[2 * 8 * 512];
    bool tilesOk = sprdata::TileTables(tiles) && WriteBin(dir + L"\\tiles.bin", tiles, sizeof(tiles));
    std::string m;
    for (int w = 0; w < 30 && m.empty(); w++) {   // (the music list is read at the first selector / start-up)
        for (const auto& t : music::TracksCopy()) if (!t.custom && !t.game) m += t.file + "|" + t.name + "\n";
        if (m.empty()) Sleep(2000);
    }
    WriteBin(dir + L"\\music.txt", m.data(), m.size());
    if (n > 600 && tilesOk) {
        std::string v = std::string(kCacheVer) + "\n";
        WriteBin(dir + L"\\complete.txt", v.data(), v.size());
    }
    Logf("editsrv: offline editor cache: %d files (%.1f MB), tiles %s, %zu music bytes%s", n, bytes / 1048576.0,
         tilesOk ? "ok" : "MISSING", m.size(), n > 600 && tilesOk ? "" : " - INCOMPLETE, tried again next start");
    return 0;
}
#endif

}  // namespace

void SetOffline(bool on) { g_offline = on; }

int OpenTabs(unsigned silentMs, bool* everSeen) {
    AcquireSRWLockExclusive(&g_tabLock);
    const DWORD now = GetTickCount();
    g_tabs.erase(std::remove_if(g_tabs.begin(), g_tabs.end(), [&](const auto& t) { return now - t.second > silentMs; }), g_tabs.end());
    int n = int(g_tabs.size());
    if (everSeen) *everSeen = g_tabSeen;
    ReleaseSRWLockExclusive(&g_tabLock);
    return n;
}

void Start(const std::wstring& editorDir, const std::wstring& paletteDir, void (*log)(const char*)) {
    if (InterlockedExchange(&g_started, 1)) return;
    g_editorDir = editorDir;
    g_paletteDir = paletteDir;
    g_log = log;
    HANDLE t = CreateThread(nullptr, 0, ServerThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
#ifndef PARTY_OFFLINE
    boxedit::SetDir(paletteDir);
    if (HANDLE ct = CreateThread(nullptr, 0, CacheThread, nullptr, 0, nullptr)) CloseHandle(ct);
#endif
}

// The port the server listens on: 0 = not yet, -1 = none could be had (party_editor.exe, kPort .. kPort + 10).
// (QoL review 2026-12-19; not in editsrv.h, which another session owns: offline_main.cpp declares it.)
int Port() { return g_port.load(); }

void OpenInBrowser() {
    wchar_t url[64];
    swprintf_s(url, L"http://127.0.0.1:%d/", PortNow());
    ShellExecuteW(nullptr, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
}

}  // namespace editsrv
