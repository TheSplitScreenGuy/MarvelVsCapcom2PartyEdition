#include "music.h"
#define NOMINMAX
#include <windows.h>
#include <xaudio2.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include "game.h"
#include "simul.h"

namespace music {
namespace {

void (*g_log)(const char*) = nullptr;
std::wstring g_dir;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}
template <class T> T Rd(uintptr_t a) { return *reinterpret_cast<const T*>(a); }

// MvC2's looping tracks (stage music + the longer menu pieces; the short jingles / non-looping pieces are
// left out). req = BGM request (= stage id for stage music; variants share files: 9 / 0xA / 0xC..0x10).
struct Vanilla { int req; const char* file; const char* name; };
constexpr Vanilla kVanilla[] = {
    {0x00, "s000", "AIRSHIP"},       {0x01, "s010", "DESERT"},       {0x02, "s020", "FACTORY"},
    {0x03, "s030", "CARNIVAL"},      {0x04, "s040", "SWAMP"},        {0x05, "s050", "CAVE"},
    {0x06, "s060", "CLOCK TOWER"},   {0x07, "s070", "GLACIER / RIVER"}, {0x08, "s080", "FINAL STAGE"},
    {0x11, "s090", "FINAL STAGE 2"}, {0x12, "s0a0", "FINAL STAGE 3"}, {0x0B, "s0b0", "TRAINING"},
    {0x1A, "rank", "RANKING"},       {0x1C, "menu", "MENU"},         {0x1D, "netw", "NETWORK"},
};
constexpr int kVanillaN = int(sizeof(kVanilla) / sizeof(kVanilla[0]));
constexpr uint32_t kBattleReqMax = 0x12;   // requests 0..0x12 = battle music

// The collection's other games (2026-12-09, TheSplitScreenGuy: "stages and music from the other games in the fighting collection"):
// their museum songs, nativeDX11x64\sound\bgm\mus\wav\<game>\*.sngw (Ogg Vorbis 48 kHz stereo like MvC2's, no loop
// points), listed by the museum's stream banks (music.arc snd_mus_bgm_<game>) and named by msg.arc menu_eng.
struct Coll { int game; const char* path; uint32_t size, samples; const char* name; };
constexpr Coll kColl[] = {
#include "colltracks.inc"
};
const char* const kTabName[kGames] = {"MVC2", "X-MEN", "MSH", "XVSF", "MSHVSF", "MVC", "PUNISHER", "CUSTOM"};

// Playing one through MvC2's BGM bank (RE 2026-12-09): the bank sound\bgm\mvc2\snd_mvc2_bgm_org_all stays loaded as
// its STQR file (header "STQR" 8, files 23, requests 30; +0x20 = file table offset 0x50, +0x28 = request table 0x3E8;
// file entries 0x28 = {u64 path offset from the bank, size, samples, channels, rate, loopStart, loopEnd, hash, 3},
// request entries 0x98). The engine doesn't read the file entries when it plays: at load it builds a runtime record
// per file (0x40) = {+0 char* path (absolute), +8 samples, +0xC channels, +0x10 rate, +0x14 size, +0x18 loopStart,
// +0x1C loopEnd, ... +0x30 index, +0x38 the playing stream} and puts a pointer to it at request entry +0x90 - the
// stream ("SR" object) copies the path from there. Request 0x13 ("open", MvC2's attract-mode opening, never asked for
// in a party fight; its record has no loop, -1 / -1): its record is pointed at the chosen song for the fight and put
// back at the next stop / play. (Patching the bank's file entry did nothing: the first try played open.sngw.)
// Two borrowed requests, taken in turn (TheSplitScreenGuy 2026-12-16: after a fight with Punisher's IRON GOLEM, a rematch with
// THEME OF WAR MACHINE still played IRON GOLEM). The song keeps looping through the rematch's select, and a play of
// the request that is already playing just lets it go on - so a new song goes through the other request: 0x14
// ("staf", the staff roll, never asked for in a party fight either). The replay (looping) uses the current one.
constexpr uint32_t kCollReqs[2] = {0x13, 0x14};
const char* const kCollReqFile[2] = {"sound\\bgm\\mvc2\\wav\\open", "sound\\bgm\\mvc2\\wav\\staf"};
int g_collSlot = 1;                        // the request (kCollReqs index) used last; the next song takes the other
uint32_t g_collReq = 0x13;                 // the request playing the borrowed song now
const uint8_t kBankHdr[16] = {'S', 'T', 'Q', 'R', 8, 0, 0, 0, 23, 0, 0, 0, 30, 0, 0, 0};
struct FileRec { const char* path; uint32_t samples, ch, rate, size, loopS, loopE; };
static_assert(sizeof(FileRec) == 0x20, "runtime file record head");
char g_collPaths[2][160];                  // the path each borrowed record points at (one per request)
// Looping: the stream takes its loop points from the file's own LoopStart / LoopEnd tags (-1 in the museum files: the
// record's loop fields don't matter - s060 kept its file open past its length, a 32 s museum song closed it), so Tick
// plays request 0x13 again (the game's queue function = our simul hook) once the song's length in MvC2 steps is over.
uint32_t g_collA = 0, g_collC = 0;         // the fight's play op's other arguments
int g_collSteps = 0, g_collLen = 0;        // steps since it (re)started / its length
bool g_collReplay = false;                 // the next request-0x13 play is our replay (keep the record borrowed)
struct Patched { uintptr_t bank; FileRec* rec; FileRec orig; };
std::vector<Patched> g_patched;            // records currently borrowed (every live copy of the bank)
std::vector<uintptr_t> g_banks;            // banks found (re-validated before use)
bool BankOk(uintptr_t b) {
    __try {
        if (memcmp(reinterpret_cast<const void*>(b), kBankHdr, 16) != 0) return false;
        const uint64_t fo = Rd<uint64_t>(b + 0x20), ro = Rd<uint64_t>(b + 0x28);
        if (fo != 0x50 || ro < fo + 23 * 0x28 || ro > 0x10000) return false;
        const uint64_t po = Rd<uint64_t>(b + fo);
        return po < 0x100000 && memcmp(reinterpret_cast<const void*>(b + po), "sound\\bgm\\mvc2\\wav\\", 19) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void ScanRegion(uintptr_t lo, uintptr_t hi) {   // (own function: __try can't share one with vector locals)
    __try {
        for (uintptr_t p = lo; p < hi; p += 16)
            if (*reinterpret_cast<const uint32_t*>(p) == 0x52515453u && BankOk(p)) g_banks.push_back(p);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Every committed private read-write region, 16-byte steps (the bank sits 16-aligned in the resource heap).
void FindBanks() {
    std::vector<uintptr_t> keep;
    for (uintptr_t b : g_banks) if (BankOk(b)) keep.push_back(b);
    if (!keep.empty()) { g_banks.swap(keep); return; }
    g_banks.clear();
    const DWORD t0 = GetTickCount();
    MEMORY_BASIC_INFORMATION mi;
    for (uintptr_t a = 0x10000; a < 0x7FFFFFFF0000ull && VirtualQuery(reinterpret_cast<void*>(a), &mi, sizeof(mi)); a = uintptr_t(mi.BaseAddress) + mi.RegionSize) {
        if (mi.State != MEM_COMMIT || mi.Type != MEM_PRIVATE || mi.Protect != PAGE_READWRITE || mi.RegionSize < 0x10000) continue;
        ScanRegion(uintptr_t(mi.BaseAddress), uintptr_t(mi.BaseAddress) + mi.RegionSize - 0x1000);
    }
    Logf("music: MvC2 BGM bank: %zu found (%lu ms)", g_banks.size(), GetTickCount() - t0);
}
void CollRestore() {
    for (const Patched& p : g_patched) {
        __try {
            if (BankOk(p.bank) && (p.rec->path == g_collPaths[0] || p.rec->path == g_collPaths[1])) *p.rec = p.orig;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    g_patched.clear();
}
// The bank's record of request kCollReqs[slot] is the untouched MvC2 song it should be (stereo 48 kHz).
bool CollRecOk(uintptr_t b, int slot) {
    __try {
        const uint64_t ro = Rd<uint64_t>(b + 0x28);
        const FileRec* rec = Rd<FileRec*>(b + ro + kCollReqs[slot] * 0x98 + 0x90);
        return rec && rec->path && memcmp(rec->path, kCollReqFile[slot], strlen(kCollReqFile[slot])) == 0 && rec->ch == 2 && rec->rate == 48000;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool CollPlay(const Track& t) {
    CollRestore();
    FindBanks();
    if (g_banks.empty()) { Logf("music: MvC2 BGM bank not found - %s not played", t.name.c_str()); return false; }
    // The request not used last (the one used last may still be playing); if its record doesn't look right, the other.
    int slot = -1;
    for (int k = 0; k < 2 && slot < 0; k++) {
        const int cand = (g_collSlot + 1 + k) % 2;
        bool ok = true;
        for (uintptr_t b : g_banks) ok &= CollRecOk(b, cand);
        if (ok) slot = cand;
        else Logf("music: request %02X's file record isn't MvC2's %s - not borrowed", kCollReqs[cand], kCollReqFile[cand] + 19);
    }
    if (slot < 0) return false;
    g_collSlot = slot;
    g_collReq = kCollReqs[slot];
    char* path = g_collPaths[slot];
    strncpy_s(g_collPaths[slot], t.file.c_str(), _TRUNCATE);
    for (uintptr_t b : g_banks) {
        __try {
            const uint64_t ro = Rd<uint64_t>(b + 0x28);
            FileRec* rec = Rd<FileRec*>(b + ro + g_collReq * 0x98 + 0x90);
            g_patched.push_back({b, rec, *rec});
            rec->path = path;
            rec->size = t.size;
            rec->samples = t.samples;
            rec->loopS = 0;                                            // the whole song loops (the museum files have
            rec->loopE = t.samples > 16 ? t.samples - 16 : t.samples;   // no loop points; MvC2's: end = samples - 16)
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }    Logf("music: battle music -> %s (%s) through request %02X", t.name.c_str(), t.file.c_str(), g_collReq);
    return !g_patched.empty();
}

std::mutex g_mx;                   // tracks list (editor thread reloads, game thread reads)
std::vector<Track> g_tracks;
int g_choice = kDefault;
bool g_enabled = false;

// ---- custom playback ------------------------------------------------------------------------------------
struct Pcm { WAVEFORMATEX fmt{}; std::vector<uint8_t> data; std::string id; };
IXAudio2* g_xa = nullptr;
IXAudio2MasteringVoice* g_master = nullptr;
IXAudio2SourceVoice* g_voice = nullptr;
WAVEFORMATEX g_voiceFmt{};
std::shared_ptr<Pcm> g_playing;    // samples of the queued buffer
std::shared_ptr<Pcm> g_cache;      // last loaded track (a rematch replays it without reading the file)
bool g_xaFailed = false, g_paused = false;
float g_fade = 1.f, g_gain = 1.f;
// "musicSync" (music.h SetCue): the match stage's cue; g_cueOn = the song playing now follows it, g_roundAt = the round's start (s)
std::string g_cueFile;
double g_cueStart = 0, g_cueLoop = 0, g_roundAt = -1, g_partFrom = 0;
bool g_cueOn = false;
uint64_t g_partBase = 0;
double NowSec() { LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); return double(t.QuadPart) / double(f.QuadPart); }
volatile DWORD g_lastStep = 0;

bool EnsureAudio() {
    if (g_xa) return true;
    if (g_xaFailed) return false;
    g_xaFailed = true;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HMODULE m = LoadLibraryW(L"xaudio2_9.dll");
    if (!m) m = LoadLibraryW(L"xaudio2_8.dll");
    using CreateFn = HRESULT(WINAPI*)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);
    auto create = m ? reinterpret_cast<CreateFn>(GetProcAddress(m, "XAudio2Create")) : nullptr;
    if (!create || FAILED(create(&g_xa, 0, XAUDIO2_DEFAULT_PROCESSOR)) || !g_xa) { Logf("music: XAudio2 not available"); g_xa = nullptr; return false; }
    if (FAILED(g_xa->CreateMasteringVoice(&g_master))) { Logf("music: no mastering voice"); g_xa->Release(); g_xa = nullptr; return false; }
    g_xaFailed = false;
    return true;
}

std::shared_ptr<Pcm> LoadWav(const std::string& id) {
    if (g_cache && g_cache->id == id) return g_cache;
    std::wstring path = g_dir + L"\\party_music\\" + std::wstring(id.begin(), id.end()) + L".wav";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return nullptr;
    _fseeki64(f, 0, SEEK_END);
    long long n = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    if (n < 44 || n > 400ll * 1024 * 1024) { fclose(f); return nullptr; }
    std::vector<uint8_t> d(static_cast<size_t>(n));
    bool ok = fread(d.data(), 1, d.size(), f) == d.size();
    fclose(f);
    if (!ok || memcmp(d.data(), "RIFF", 4) || memcmp(d.data() + 8, "WAVE", 4)) return nullptr;
    auto p = std::make_shared<Pcm>();
    p->id = id;
    bool haveFmt = false;
    for (size_t o = 12; o + 8 <= d.size();) {
        uint32_t len;
        memcpy(&len, d.data() + o + 4, 4);
        size_t body = o + 8, end = (std::min)(d.size(), body + size_t(len));
        if (!memcmp(d.data() + o, "fmt ", 4) && end - body >= 16) { memcpy(&p->fmt, d.data() + body, 16); p->fmt.cbSize = 0; haveFmt = true; }
        else if (!memcmp(d.data() + o, "data", 4)) p->data.assign(d.begin() + body, d.begin() + end);
        o = body + size_t(len) + (len & 1);
    }
    if (!haveFmt || p->fmt.wFormatTag != WAVE_FORMAT_PCM || p->fmt.wBitsPerSample != 16 || p->fmt.nChannels < 1 ||
        p->fmt.nChannels > 2 || p->data.size() < 4 || p->fmt.nBlockAlign != p->fmt.nChannels * 2 || p->fmt.nSamplesPerSec < 1000 || p->fmt.nSamplesPerSec > 200000)   // (a broken header: division by 0)
        return nullptr;
    g_cache = p;
    return p;
}

// The volume of MvC2's own music (2026-12-23, user: custom songs ignored the collection's volume). A fight's music plays in the
// sound manager's "Event" category (+0x33290) and its effects in "Env" (+0x33284); FUN_14006C7A0 sets both (0..1) from the
// collection's game volume (settings +0x38) x MvC2's own music / effects volume (state +0x2CC / +0x2D0), x a fixed trim per
// game (dB, state +0x4634: divided out here, our files don't have it). BgmMasterVol (+0x33280), used here before, is only the
// collection's menu music: kMenuDefault is its value at the default setting, kept so custom songs stay as loud as they were.
float CategoryGain(uintptr_t s, size_t cat) {
    float g = Rd<float>(s + cat);
    if (!(g >= 0.f && g <= 4.f)) return 1.f;
    const uintptr_t st = Rd<uintptr_t>(0x140ACD3A0);
    const float db = st ? Rd<float>(st + 0x4634) : 0.f;
    if (db > -40.f && db < 24.f) g /= std::pow(10.f, db / 20.f);
    return (std::min)(g, 1.f);
}
constexpr float kMenuDefault = 0.794f;
float GameMusicGain() {
    __try {
        uintptr_t s = Rd<uintptr_t>(0x142EBC010);
        if (!s) return kMenuDefault;
        float t = Rd<float>(s + 0x33278);
        if (!(t >= 0.f && t <= 4.f)) t = 1.f;
        return t * kMenuDefault * CategoryGain(s, 0x33290);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return kMenuDefault;
    }
}
// The fight's sound effects the same way ("Env", +0x33284; 2026-12-23, user: stage sounds + replaced character sounds should
// follow the game's effects volume; they read SeMasterVol +0x3327C before, the collection menus' own effects volume).
// kMenuSeDefault: SeMasterVol at the default setting (0.531, read from the running game 2026-12-23 with BgmMasterVol at its 0.794),
// so these sounds stay as loud as they were.
constexpr float kMenuSeDefault = 0.531f;
float GameEffectsGain() {
    __try {
        uintptr_t s = Rd<uintptr_t>(0x142EBC010);
        if (!s) return kMenuSeDefault;
        float t = Rd<float>(s + 0x33278);
        if (!(t >= 0.f && t <= 4.f)) t = 1.f;
        return t * kMenuSeDefault * CategoryGain(s, 0x33284);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return kMenuSeDefault;
    }
}
void ApplyVolume() {
    if (g_voice) g_voice->SetVolume(GameMusicGain() * g_fade * g_gain);
}

void StopCustom() {
    if (!g_voice || !g_playing) return;
    g_voice->Stop();
    g_voice->FlushSourceBuffers();
    g_cueOn = false;
    g_playing.reset();   // FlushSourceBuffers is asynchronous, but g_cache keeps the samples alive
    g_paused = false;
    Logf("music: custom track stopped");
}

// The playing song again from `from` seconds, looping [loopA, loopB) for ever (seconds; loopB 0 = to the end). false = it stays as it was.
bool PlayPart(double from, double loopA, double loopB) {
    if (!g_voice || !g_playing) return false;
    const Pcm& p = *g_playing;
    const double rate = double(p.fmt.nSamplesPerSec);
    const uint32_t total = uint32_t(p.data.size() / p.fmt.nBlockAlign), end = loopB > 0 ? (std::min)(total, uint32_t(loopB * rate)) : total;
    const uint32_t a = uint32_t(loopA * rate), f = uint32_t(from * rate);
    if (end < 2 || a + 1 >= end || f + 1 >= end) return false;
    XAUDIO2_BUFFER b{};
    b.AudioBytes = total * p.fmt.nBlockAlign; b.pAudioData = p.data.data();
    b.PlayBegin = f; b.PlayLength = end - f; b.LoopBegin = a; b.LoopLength = end - a; b.LoopCount = XAUDIO2_LOOP_INFINITE;
    g_voice->Stop();
    g_voice->FlushSourceBuffers();
    if (FAILED(g_voice->SubmitSourceBuffer(&b))) { Logf("music: the song's part at %.2f s was refused", from); return false; }
    XAUDIO2_VOICE_STATE s{}; g_voice->GetState(&s);
    g_partBase = s.SamplesPlayed; g_partFrom = from;
    g_voice->Start();
    g_paused = false;
    return true;
}
// Where the song has to be now: start + the round's time, past the end wrapped into the loop.
double CueAt() {
    const double len = double(g_playing->data.size() / g_playing->fmt.nBlockAlign) / g_playing->fmt.nSamplesPerSec;
    double at = g_cueStart + (std::max)(0.0, NowSec() - g_roundAt);
    if (at >= len - 0.01) at = g_cueLoop + fmod(at - g_cueLoop, len - g_cueLoop);
    return (std::min)(at, len - 0.01);
}

bool StartCustom(const Track& t) {
    g_cueOn = false;
    auto p = LoadWav(t.file);
    if (!p) { Logf("music: custom track '%s' could not be read", t.file.c_str()); return false; }
    if (!EnsureAudio()) return false;
    if (g_voice && memcmp(&g_voiceFmt, &p->fmt, sizeof(WAVEFORMATEX)) != 0) { g_voice->DestroyVoice(); g_voice = nullptr; }
    if (!g_voice) {
        if (FAILED(g_xa->CreateSourceVoice(&g_voice, &p->fmt))) { g_voice = nullptr; return false; }
        g_voiceFmt = p->fmt;
    }
    g_voice->Stop();
    g_voice->FlushSourceBuffers();
    XAUDIO2_BUFFER b{};
    b.AudioBytes = UINT32(p->data.size() - p->data.size() % p->fmt.nBlockAlign);
    b.pAudioData = p->data.data();
    b.LoopCount = XAUDIO2_LOOP_INFINITE;   // the whole file loops
    g_playing = p;
    g_gain = t.gain;
    g_paused = false;
    ApplyVolume();
    const double secs = double(p->data.size() / p->fmt.nBlockAlign) / p->fmt.nSamplesPerSec;
    if (!g_cueFile.empty() && t.file == g_cueFile) {   // "musicSync": the lead-in until the round starts
        if (g_cueLoop > g_cueStart && g_cueLoop < secs - 1.0) {
            const bool on = g_roundAt >= 0;   // (the usual case: the round's clock already runs, join it where it is)
            const double at = on ? CueAt() : 0;
            g_cueOn = on ? PlayPart(at, g_cueLoop, 0) : g_cueStart < 0.1 || PlayPart(0, 0, g_cueStart);
            Logf("music: '%s' follows the round: %s %.2f s (round start = %.2f s, loop from %.2f s)", t.name.c_str(), on ? "joins at" : g_cueStart < 0.1 ? "silent until the round," : "lead-in from", at, g_cueStart, g_cueLoop);
            if (g_cueOn) return true;
        } else Logf("music: '%s': musicSync %.2f, %.2f doesn't fit a song of %.1f s: played as usual", t.name.c_str(), g_cueStart, g_cueLoop, secs);
    }
    if (FAILED(g_voice->SubmitSourceBuffer(&b))) { g_playing.reset(); return false; }
    g_voice->Start();
    Logf("music: custom track '%s' playing (%u Hz, %u ch, %.0f s)", t.name.c_str(), unsigned(p->fmt.nSamplesPerSec),
         unsigned(p->fmt.nChannels), double(b.AudioBytes) / p->fmt.nAvgBytesPerSec);
    return true;
}

uint32_t g_rng = GetTickCount() * 2654435761u;
int RandomIn(const std::vector<int>& pool) {
    if (pool.empty()) return -1;
    g_rng = g_rng * 1103515245u + 12345u;
    return pool[(g_rng >> 16) % uint32_t(pool.size())];
}

// ---- now playing + Danger Room song change (TheSplitScreenGuy 2026-12-17) ------------------------------------------------
uint32_t g_nowSerial = 0;
std::string g_nowName;
int g_nowGame = 0;
int g_curTrack = -1;                       // g_tracks index playing (-1 = unknown)
int g_songSteps = 0, g_songLen = 0;        // MvC2 steps since the song started / its length (0 = unknown)
uint32_t g_lastReq = 0xFFFFFFFFu, g_lastA = 0, g_lastC = 0;   // the fight's battle-music play (before our swap)
bool g_haveStop = false;
uint32_t g_stopA = 0, g_stopB = 0, g_stopC = 0;               // the game's last stop command (sent before a change)
bool g_cycle = false, g_cycling = false;
bool g_onStage = false;              // Danger Room: the song changes with the stage, not when it ends (SetCycleOnStage)
volatile LONG g_stageChanged = 0;    // StageChanged: a Danger Room stage switch since the last Tick
// Song over -> the same song again (TheSplitScreenGuy 2026-12-17: a collection song went silent at its end): stop + play through
// the queue like the Danger Room change, Resolve keeping the current track, no new banner.
bool g_repeating = false;
// A choice made but the game never asked for the battle music (TheSplitScreenGuy 2026-12-17: after a Danger Room match the next
// stage on the same base stage kept the old song - the game only re-requests a song it isn't playing): the mod asks.
bool g_needReq = false;
int g_waitSteps = 0;
// Side-by-side matches (2026-12-29, TheSplitScreenGuy: no music in a tournament): the game asks for a song only when it isn't the one it
// thinks is playing, and that is one note for all matches - when a match other than the shown one loaded first, its request was
// dropped and the shown one never asked. Such a request is remembered and played by the mod once the fight runs.
bool g_battleOn = false;    // battle music was queued since the last stop / menu music
bool g_hiddenReq = false;   // the wait is for a hidden match's request (short wait)
volatile LONG g_banner = 1;
// One play-through of a vanilla song in steps: samples of the last Ogg page (granule position) / 48 kHz x 60.
std::vector<std::pair<std::string, int>> g_vanLen;
int VanillaSteps(const std::string& file) {
    for (auto& p : g_vanLen) if (p.first == file) return p.second;
    int steps = 0;
    std::wstring path = g_dir + L"\\" + std::wstring(VanillaDir(), VanillaDir() + strlen(VanillaDir())) + L"\\" +
                        std::wstring(file.begin(), file.end()) + L".sngw";
    FILE* f = nullptr;
    if (!_wfopen_s(&f, path.c_str(), L"rb") && f) {
        _fseeki64(f, 0, SEEK_END);
        const long long n = _ftelli64(f), take = n < 65536 ? n : 65536;
        std::vector<uint8_t> d(size_t(take > 0 ? take : 0));
        _fseeki64(f, n - take, SEEK_SET);
        if (!d.empty() && fread(d.data(), 1, d.size(), f) == d.size())
            for (size_t o = d.size() >= 14 ? d.size() - 14 : 0; o-- > 0;)
                if (!memcmp(d.data() + o, "OggS", 4)) {
                    int64_t g;
                    memcpy(&g, d.data() + o + 6, 8);
                    if (g > 48000 && g < 48000ll * 1200) steps = int(g * 60 / 48000);
                    break;
                }
        fclose(f);
    }
    if (!steps) Logf("music: length of %s not found - Danger Room change after 150 s", file.c_str());
    g_vanLen.push_back({file, steps ? steps : 150 * 60});
    return g_vanLen.back().second;
}
int g_testSecs = 0;   // [debug] songSecs: every song "ends" after this many seconds (tests of the Danger Room change)
void NoteSong(int track, int lenSteps) {
    if (track < 0 || track >= int(g_tracks.size())) return;
    if (g_testSecs > 0) lenSteps = g_testSecs * 60;
    const Track& t = g_tracks[size_t(track)];
    g_curTrack = track;
    g_nowName = t.name;
    g_nowGame = t.game;
    g_songSteps = 0;
    g_songLen = lenSteps;
    if (g_repeating) return;   // the same song again: no banner, no log line
    g_nowSerial++;
    Logf("music: now playing %s (%s, %d s)", t.name.c_str(), TabName(t.game), lenSteps / 60);
}
// The stage's own song (request b, the variants mapped to their main stage's file: 9 / 0xA -> 0 / 1, 0xC..0x10 -> 3..7).
void NoteVanillaReq(uint32_t b) {
    const uint32_t r = b == 9 ? 0 : b == 0xA ? 1 : (b >= 0xC && b <= 0x10) ? b - 9 : b;
    for (int i = 0; i < kVanillaN && i < int(g_tracks.size()); i++)
        if (uint32_t(kVanilla[i].req) == r) { NoteSong(i, VanillaSteps(kVanilla[i].file)); return; }
}
// ---- Favourite songs (TheSplitScreenGuy 2026-12-18): <game>\party_music\favorites.ini [favorites] songs=<Track::file>|... (in the order
// they were starred). Game thread; the editor writes the same file and asks for a Reload.
std::vector<std::string> g_favs;
std::wstring FavPath() { return g_dir.empty() ? std::wstring() : g_dir + L"\\party_music\\favorites.ini"; }
void FavLoad() {
    g_favs.clear();
    const std::wstring path = FavPath();
    if (path.empty()) return;
    std::vector<wchar_t> buf(32768);
    GetPrivateProfileStringW(L"favorites", L"songs", L"", buf.data(), DWORD(buf.size()), path.c_str());
    std::string cur;
    for (const wchar_t* q = buf.data();; q++) {
        if (*q == L'|' || !*q) {
            if (!cur.empty() && std::find(g_favs.begin(), g_favs.end(), cur) == g_favs.end()) g_favs.push_back(cur);
            cur.clear();
            if (!*q) break;
        } else cur.push_back(char(*q));
    }
}
void FavSave() {
    const std::wstring path = FavPath();
    if (path.empty()) return;
    CreateDirectoryW((g_dir + L"\\party_music").c_str(), nullptr);
    std::wstring s;
    for (const auto& f : g_favs) { if (!s.empty()) s += L'|'; s += std::wstring(f.begin(), f.end()); }
    WritePrivateProfileStringW(L"favorites", L"songs", s.c_str(), path.c_str());
}
bool IsFavFile(const std::string& file) { return std::find(g_favs.begin(), g_favs.end(), file) != g_favs.end(); }

// A Danger Room change applies to random choices and STAGE DEFAULT, not to one chosen song.
bool ChoiceCycles() { return g_choice < 0; }

// The track for this play: -1 = the game's own request.
int Resolve() {
    if (g_repeating && g_curTrack >= 0 && g_curTrack < int(g_tracks.size())) return g_curTrack;
    int choice = g_choice;
    if (g_cycling && choice == kDefault) choice = kRandomAll;   // Danger Room: after the stage's own song, any
    std::vector<int> pool;
    for (int i = 0; i < int(g_tracks.size()); i++) {
        const Track& t = g_tracks[size_t(i)];
        if (choice == kRandomAll || (choice == kRandomMvc2 && t.game == 0) || (choice == kRandomCustom && t.custom)) pool.push_back(i);
    }
    if (choice >= 0) return choice < int(g_tracks.size()) ? choice : -1;
    if (choice == kDefault) return -1;
    if (choice <= kRandomGame0) {
        pool.clear();
        for (int i = 0; i < int(g_tracks.size()); i++) if (g_tracks[size_t(i)].game == kRandomGame0 - choice) pool.push_back(i);
    }
    if (choice == kRandomFav) {   // the starred songs (none left: all)
        for (int i = 0; i < int(g_tracks.size()); i++) if (IsFavFile(g_tracks[size_t(i)].file)) pool.push_back(i);
        if (pool.empty()) for (int i = 0; i < int(g_tracks.size()); i++) pool.push_back(i);
    }
    if (choice == kDangerRoom) {
        for (int i = 0; i < int(g_tracks.size()); i++) if (DangerRoomSongOn(g_tracks[size_t(i)])) pool.push_back(i);
        if (pool.empty()) for (int i = 0; i < int(g_tracks.size()); i++) pool.push_back(i);
    }
    // Danger Room (TheSplitScreenGuy 2026-12-20: "it sometimes plays the same song again and again"): a shuffle - every song of the
    // pool once before any comes back (g_played), and never the one that just ended first in the next round
    static std::vector<int> played;
    const bool dr = g_cycling || choice == kDangerRoom;
    if (dr && pool.size() > 1) {
        if (g_curTrack >= 0 && std::find(played.begin(), played.end(), g_curTrack) == played.end()) played.push_back(g_curTrack);
        std::vector<int> fresh;
        for (int t : pool) if (std::find(played.begin(), played.end(), t) == played.end()) fresh.push_back(t);
        if (fresh.empty()) {   // the whole pool has played: a new round
            played.clear();
            for (int t : pool) if (t != g_curTrack) fresh.push_back(t);
        }
        const int t = RandomIn(fresh);
        played.push_back(t);
        return t;
    }
    return RandomIn(pool);
}

// Sound queue filter (game thread): battle-music plays get the chosen track.
bool Filter(uint32_t op, uint32_t& a, uint32_t& b, uint32_t& c) {
    std::lock_guard<std::mutex> lk(g_mx);
    if (op == 2) {   // volume / fade of the music (0..127)
        g_fade = float(b & 0x7F) / 127.f;
        ApplyVolume();
        return true;
    }
    if (op == 0) {
        g_battleOn = false;
        StopCustom(); CollRestore();
        g_haveStop = true; g_stopA = a; g_stopB = b; g_stopC = c;
        if (!g_cycling && !g_repeating) { g_curTrack = -1; g_songLen = 0; }
        return true;
    }
    if (op != 1) return true;
    if (g_collReplay && b == g_collReq) { g_collReplay = false; return true; }
    StopCustom();
    CollRestore();
    if (b > kBattleReqMax) { g_battleOn = false; g_songLen = 0; return true; }   // menu / ranking music: no banner, no change
    g_lastReq = b; g_lastA = a; g_lastC = c;
    g_needReq = g_hiddenReq = false;
    g_battleOn = true;
    const uint32_t own = b;
    if (!g_enabled) return true;
    int t = Resolve();
    if (t < 0) { NoteVanillaReq(own); return true; }
    const Track& tr = g_tracks[size_t(t)];
    if (tr.game > 0 && tr.game < kGameCustom) {
        if (CollPlay(tr)) {
            b = g_collReq;
            g_collA = a; g_collC = c;
            g_collSteps = 0;
            g_collLen = int(uint64_t(tr.samples) * 60 / 48000) + 2;
            NoteSong(t, g_collLen);
        } else NoteVanillaReq(own);
        return true;   // (couldn't: the stage's own music)
    }
    if (!tr.custom) {
        Logf("music: battle music request %02X -> %02X (%s)", b, tr.req, tr.name.c_str());
        b = uint32_t(tr.req);
        NoteSong(t, VanillaSteps(tr.file));
        return true;
    }
    if (StartCustom(tr)) {   // the game's track isn't queued
        const Pcm& p = *g_playing;
        NoteSong(t, p.fmt.nAvgBytesPerSec ? int(double(p.data.size()) / p.fmt.nAvgBytesPerSec * 60.0) : 0);
        return false;
    }
    NoteVanillaReq(own);
    return true;                         // couldn't play it: the stage's own music
}

void HiddenPlay(uint32_t a, uint32_t b, uint32_t c) {
    std::lock_guard<std::mutex> lk(g_mx);
    if (b > kBattleReqMax) return;
    Logf("music: battle music %02X asked for by another match%s", b, g_battleOn ? " (already playing)" : "");
    g_lastReq = b; g_lastA = a; g_lastC = c;
    if (g_battleOn) return;
    g_needReq = g_hiddenReq = true;
    g_waitSteps = 0;
}

// Pause watch: MvC2 doesn't step while the collection's pause menu is open (or the game is left); the custom
// voice is paused then and resumed by the next Tick.
DWORD WINAPI PauseWatch(LPVOID) {
    for (;;) {
        Sleep(50);
        std::lock_guard<std::mutex> lk(g_mx);
        if (g_voice && g_playing && !g_paused && GetTickCount() - g_lastStep > 150) { g_voice->Stop(); g_paused = true; }
    }
}

}  // namespace

float EffectsGain() { return GameEffectsGain(); }
void SetLog(void (*log)(const char*)) { g_log = log; }
void SetDir(const std::wstring& gameDir) { g_dir = gameDir; }

void Install() {
    static bool done = false;
    if (done) return;
    done = true;
    Reload();
    simul::SetBgmFilter(&Filter);
    simul::SetHiddenBgm(&HiddenPlay);
    CloseHandle(CreateThread(nullptr, 0, PauseWatch, nullptr, 0, nullptr));
}

void Reload() {
    std::vector<Track> t;
    for (const Vanilla& v : kVanilla) {
        Track x;
        x.name = v.name; x.req = v.req; x.file = v.file;
        t.push_back(x);
    }
    for (const Coll& c : kColl) {
        Track x;
        x.name = c.name; x.file = c.path; x.game = c.game; x.size = c.size; x.samples = c.samples;
        t.push_back(x);
    }
    FILE* f = nullptr;
    std::wstring idx = g_dir + L"\\party_music\\tracks.txt";
    int custom = 0;
    if (!_wfopen_s(&f, idx.c_str(), L"rb") && f) {
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            size_t n = strlen(line);
            while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
            char* p1 = strchr(line, '|');
            char* p2 = p1 ? strchr(p1 + 1, '|') : nullptr;
            if (!p1 || !p2) continue;
            *p1 = 0; *p2 = 0;
            Track x;
            x.custom = true;
            x.game = kGameCustom;
            x.file = line;
            x.gain = float(atof(p1 + 1));
            if (!(x.gain > 0.f && x.gain <= 4.f)) x.gain = 1.f;
            x.name = p2 + 1;
            for (auto& ch : x.name) ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
            if (x.file.empty() || x.file.size() > 48 || x.name.empty()) continue;
            t.push_back(x);
            custom++;
        }
        fclose(f);
    }
    std::lock_guard<std::mutex> lk(g_mx);
    // Keep the choice pointing at the same track (custom ones may be added / removed by the editor).
    std::string keep = g_choice >= 0 && g_choice < int(g_tracks.size()) ? g_tracks[size_t(g_choice)].file : "";
    g_tracks.swap(t);
    if (g_choice >= 0) {
        int found = kDefault;
        for (int i = 0; i < int(g_tracks.size()); i++) if (g_tracks[size_t(i)].file == keep) found = i;
        g_choice = found;
    }
    if (g_choice == kRandomCustom && !custom) g_choice = kRandomAll;
    FavLoad();
    static int lastCustom = -1;
    if (custom != lastCustom) { lastCustom = custom; Logf("music: %d vanilla + %d collection + %d custom tracks", kVanillaN, int(sizeof(kColl) / sizeof(kColl[0])), custom); }
}

const std::vector<Track>& Tracks() { return g_tracks; }
std::vector<Track> TracksCopy() { std::lock_guard<std::mutex> lk(g_mx); return g_tracks; }
bool AnyCustom() {
    for (const Track& t : g_tracks) if (t.custom) return true;
    return false;
}
std::vector<int> Entries() {
    std::vector<int> e = {kDefault, kRandomAll, kRandomMvc2};
    if (AnyCustom()) e.push_back(kRandomCustom);
    for (int i = 0; i < int(g_tracks.size()); i++) e.push_back(i);
    return e;
}
int RandomOf(int game) { return game == kTabFav ? kRandomFav : game == 0 ? kRandomMvc2 : game == kGameCustom ? kRandomCustom : kRandomGame0 - game; }
const char* TabName(int game) { return game == kTabFav ? "* FAVORITES" : game >= 0 && game < kGames ? kTabName[game] : "?"; }
int SelectorTabs(int* out) { out[0] = kTabFav; return 1 + Tabs(out + 1); }
bool IsFavorite(int track) { return track >= 0 && track < int(g_tracks.size()) && IsFavFile(g_tracks[size_t(track)].file); }
bool ToggleFavorite(int track) {
    if (track < 0 || track >= int(g_tracks.size())) return false;
    const std::string& f = g_tracks[size_t(track)].file;
    auto it = std::find(g_favs.begin(), g_favs.end(), f);
    const bool on = it == g_favs.end();
    if (on) g_favs.push_back(f); else g_favs.erase(it);
    FavSave();
    Logf("music: favourite %s %s", on ? "added" : "removed", g_tracks[size_t(track)].name.c_str());
    return on;
}
int FavoriteCount() { int n = 0; for (const Track& t : g_tracks) if (IsFavFile(t.file)) n++; return n; }
int Tabs(int* out) {
    int n = 0;
    for (int g = 0; g < kGames; g++) {
        bool any = false;
        for (const Track& t : g_tracks) if (t.game == g) { any = true; break; }
        if (any) out[n++] = g;
    }
    return n;
}
std::vector<int> Entries(int tab) {
    if (tab == kTabFav) {   // STAGE DEFAULT, RANDOM (ALL), RANDOM (FAVORITES) once something is starred, the starred songs
        std::vector<int> e = {kDefault, kRandomAll};
        std::vector<int> songs;
        for (const auto& f : g_favs)
            for (int i = 0; i < int(g_tracks.size()); i++) if (g_tracks[size_t(i)].file == f) { songs.push_back(i); break; }
        if (!songs.empty()) e.push_back(kRandomFav);
        e.insert(e.end(), songs.begin(), songs.end());
        return e;
    }
    std::vector<int> e = {kDefault, kRandomAll, RandomOf(tab)};
    for (int i = 0; i < int(g_tracks.size()); i++) if (g_tracks[size_t(i)].game == tab) e.push_back(i);
    return e;
}
std::string EntryName(int entry) {
    switch (entry) {
    case kDefault: return "STAGE DEFAULT";
    case kRandomAll: return "RANDOM (ALL)";
    case kRandomMvc2: return "RANDOM (MVC2)";
    case kRandomCustom: return "RANDOM (CUSTOM)";
    case kDangerRoom: return "DANGER ROOM MIX";
    case kRandomFav: return "RANDOM (FAVORITES)";
    default:
        if (entry <= kRandomGame0) return std::string("RANDOM (") + TabName(kRandomGame0 - entry) + ")";
        return entry >= 0 && entry < int(g_tracks.size()) ? g_tracks[size_t(entry)].name : "?";
    }
}
void Choose(int entry) {
    std::lock_guard<std::mutex> lk(g_mx);
    g_choice = entry;
    g_collLen = 0; g_collSteps = 0;   // (the last match's song: its replay timer must not run into this match)
    g_needReq = true; g_hiddenReq = false; g_waitSteps = 0;
    Logf("music: chosen %s", EntryName(entry).c_str());
}
int Chosen() { return g_choice; }
void SetEnabled(bool on) { g_enabled = on; }

volatile LONG g_reloadReq = 0;
void RequestReload() { InterlockedExchange(&g_reloadReq, 1); }

void SetCue(const std::string& file, double start, double loop) {
    std::lock_guard<std::mutex> lk(g_mx);
    g_cueFile = file; g_cueStart = start; g_cueLoop = loop;
}
void RoundStarted() {
    std::lock_guard<std::mutex> lk(g_mx);
    g_roundAt = NowSec();
    if (!g_cueOn || !g_playing) return;
    if (PlayPart(g_cueStart, g_cueLoop, 0)) Logf("music: the round starts: song at %.2f s", g_cueStart);
}
void RoundReset() { std::lock_guard<std::mutex> lk(g_mx); g_roundAt = -1; }
void NoteCue(const char* what) {
    std::lock_guard<std::mutex> lk(g_mx);
    if (!g_cueOn || !g_voice || !g_playing || g_roundAt < 0) return;
    XAUDIO2_VOICE_STATE s{}; g_voice->GetState(&s);
    const double len = double(g_playing->data.size() / g_playing->fmt.nBlockAlign) / g_playing->fmt.nSamplesPerSec;
    double at = g_partFrom + double(s.SamplesPlayed - g_partBase) / g_playing->fmt.nSamplesPerSec;
    if (at >= len) at = g_cueLoop + fmod(at - g_cueLoop, len - g_cueLoop);
    Logf("music: %s: song at %.2f s, round clock says %.2f s", what, at, CueAt());
}

void Tick(bool inMatch) {
    g_lastStep = GetTickCount();
    if (InterlockedExchange(&g_reloadReq, 0)) Reload();
    bool replay = false, change = false, ask = false;
    {
        std::lock_guard<std::mutex> lk(g_mx);
        if (inMatch && g_songLen > 0) g_songSteps++;
        // Danger Room: the song is over -> the game's stop, then its battle-music play again (Filter picks a new one).
        // ("when the stage changes", TheSplitScreenGuy 2026-12-19: the song loops instead, and the next one comes with the next stage)
        const bool stageNow = InterlockedExchange(&g_stageChanged, 0) != 0;
        if (g_enabled && g_cycle && inMatch && ChoiceCycles() && g_lastReq <= kBattleReqMax &&
            (g_onStage ? stageNow : g_songLen > 0 && g_songSteps >= g_songLen)) {
            change = true;
            g_songSteps = 0;
        } else if (!g_patched.empty() && inMatch && g_collLen > 0 && ++g_collSteps >= g_collLen && g_lastReq <= kBattleReqMax) {
            g_collSteps = 0;
            replay = true;
        }
        // A new choice, the match running 6 s, and still no battle-music request: ask for it ourselves.
        if (!inMatch) g_waitSteps = 0;
        else if ((g_enabled || g_hiddenReq) && g_needReq && ++g_waitSteps >= (g_hiddenReq ? 30 : 360) && g_lastReq <= kBattleReqMax) { g_needReq = g_hiddenReq = false; ask = true; }
    }
    auto queue = reinterpret_cast<void (*)(uint32_t, uint32_t, uint32_t, uint32_t)>(0x14006B5D0);
    if (change) {   // (outside the lock: the queue runs Filter)
        Logf(g_onStage ? "music: Danger Room - new stage, next song" : "music: Danger Room - song over, next one");
        g_cycling = true;
        if (g_haveStop) queue(0, g_stopA, g_stopB, g_stopC);
        queue(1, g_lastA, g_lastReq, g_lastC);
        g_cycling = false;
    } else if (replay) {   // the same song from the start (a play alone, without the stop, stayed silent)
        Logf("music: collection song over - again");
        g_repeating = true;
        if (g_haveStop) queue(0, g_stopA, g_stopB, g_stopC);
        queue(1, g_lastA, g_lastReq, g_lastC);
        g_repeating = false;
    } else if (ask) {
        Logf("music: the game didn't ask for battle music this match - playing the choice (%s)", EntryName(g_choice).c_str());
        if (g_haveStop) queue(0, g_stopA, g_stopB, g_stopC);
        queue(1, g_lastA, g_lastReq, g_lastC);
    }
    std::lock_guard<std::mutex> lk(g_mx);
    if (!g_voice || !g_playing) return;
    if (!inMatch) { StopCustom(); return; }   // back at a select / menu without a stop command
    if (g_paused) {
        // (a song on the round clock goes on where the stage's triggers are by now)
        if (g_cueOn && g_roundAt >= 0) { const double at = CueAt(); if (PlayPart(at, g_cueLoop, 0)) Logf("music: after the pause the song goes on at %.2f s", at); }
        if (g_paused) { g_voice->Start(); g_paused = false; }
    }
    static int n = 0;
    if ((++n % 30) == 0) ApplyVolume();      // follows the collection's volume settings
}

const char* VanillaDir() { return "nativeDX11x64\\sound\\bgm\\mvc2\\wav"; }

namespace {
std::vector<std::string> g_drOffGames, g_drOffSongs;
bool g_drFavOnly = false;   // Danger Room MUSIC page "FAVOURITE SONGS ONLY" (TheSplitScreenGuy 2026-12-18)
}
void SetDangerRoomOff(const std::vector<std::string>& offGames, const std::vector<std::string>& offSongs, bool favOnly) {
    std::lock_guard<std::mutex> lk(g_mx);
    g_drOffGames = offGames;
    g_drOffSongs = offSongs;
    g_drFavOnly = favOnly;
}
bool DangerRoomSongOn(const Track& t) {
    if (g_drFavOnly && !IsFavFile(t.file)) return false;
    for (const auto& g : g_drOffGames) if (g == TabName(t.game)) return false;
    for (const auto& f : g_drOffSongs) if (f == t.file) return false;
    return true;
}
uint32_t NowSerial() { return g_nowSerial; }
std::string NowName() { std::lock_guard<std::mutex> lk(g_mx); return g_nowName; }
int NowGame() { return g_nowGame; }
void SetCycle(bool on) { g_cycle = on; }
void SetCycleOnStage(bool on) { g_onStage = on; Logf("music: Danger Room songs change %s", on ? "with the stage" : "when a song ends"); }
void StageChanged() { InterlockedExchange(&g_stageChanged, 1); }
void SetTestSongSecs(int secs) { g_testSecs = secs; }
bool SongBanner() { return g_banner != 0; }
void SetSongBanner(bool on) { InterlockedExchange(&g_banner, on ? 1 : 0); }

}  // namespace music
