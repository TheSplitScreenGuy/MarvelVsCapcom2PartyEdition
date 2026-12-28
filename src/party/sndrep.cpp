#include "sndrep.h"
#define NOMINMAX
#include <windows.h>
#include <xaudio2.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <vector>
#include "skins.h"
#include "game.h"
#include "vsel.h"
#include "music.h"

namespace sndrep {
namespace {

constexpr uintptr_t kFighterSound = 0x140609990;   // void FUN_140609990(obj, u8 soundNo)
constexpr uintptr_t kRemapTable   = 0x140A6BAF0;   // u8* per character: sound remap when mode +0x45 is set
// Prologue: mov [rsp+10],rbx / mov [rsp+18],rsi / push rdi / sub rsp,60 (15 bytes, no RIP-relative).
constexpr uint8_t kPrologue[15] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x60};

std::wstring g_dir;
void (*g_log)(const char*) = nullptr;
using FighterSoundFn = void (*)(uintptr_t obj, uint8_t n);
FighterSoundFn g_orig = nullptr;
volatile LONG g_installed = 0;
volatile LONG g_gen = 1;     // bumped by Invalidate (editor thread)
LONG g_haveGen = 0;          // game thread

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}

// ---- clips: 16-bit PCM WAV (the editor always saves this), cached per path ("" = missing)
struct Clip { WAVEFORMATEX fmt{}; std::vector<uint8_t> data; };
std::map<std::wstring, std::shared_ptr<Clip>> g_clips;

std::shared_ptr<Clip> LoadWav(const std::wstring& path) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return nullptr;
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && d.size() < 16u * 1024 * 1024) d.insert(d.end(), buf, buf + n);
    fclose(f);
    if (d.size() < 44 || memcmp(d.data(), "RIFF", 4) || memcmp(d.data() + 8, "WAVE", 4)) return nullptr;
    auto c = std::make_shared<Clip>();
    bool haveFmt = false;
    for (size_t p = 12; p + 8 <= d.size();) {
        uint32_t len;
        memcpy(&len, d.data() + p + 4, 4);
        size_t body = p + 8, end = (std::min)(d.size(), body + size_t(len));
        if (!memcmp(d.data() + p, "fmt ", 4) && end - body >= 16) {
            memcpy(&c->fmt, d.data() + body, 16);
            c->fmt.cbSize = 0;
            haveFmt = true;
        } else if (!memcmp(d.data() + p, "data", 4)) {
            c->data.assign(d.begin() + body, d.begin() + end);
        }
        p = body + size_t(len) + (len & 1);
    }
    if (!haveFmt || c->fmt.wFormatTag != WAVE_FORMAT_PCM || c->fmt.wBitsPerSample != 16 || c->fmt.nChannels < 1 ||
        c->fmt.nChannels > 2 || c->data.empty() || c->fmt.nBlockAlign != c->fmt.nChannels * 2 || c->fmt.nSamplesPerSec < 1000 || c->fmt.nSamplesPerSec > 200000)   // (a broken header: division by 0)
        return nullptr;
    return c;
}

// ---- XAudio2 output (created on first use)
IXAudio2* g_xa = nullptr;
IXAudio2MasteringVoice* g_master = nullptr;
struct Voice { IXAudio2SourceVoice* v = nullptr; WAVEFORMATEX fmt{}; std::shared_ptr<Clip> playing; };
Voice g_voice[6];
bool g_xaFailed = false;

bool EnsureAudio() {
    if (g_xa) return true;
    if (g_xaFailed) return false;
    g_xaFailed = true;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HMODULE m = LoadLibraryW(L"xaudio2_9.dll");
    if (!m) m = LoadLibraryW(L"xaudio2_8.dll");
    using CreateFn = HRESULT(WINAPI*)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);
    auto create = m ? reinterpret_cast<CreateFn>(GetProcAddress(m, "XAudio2Create")) : nullptr;
    if (!create || FAILED(create(&g_xa, 0, XAUDIO2_DEFAULT_PROCESSOR)) || !g_xa) { Logf("sndrep: XAudio2 not available"); g_xa = nullptr; return false; }
    if (FAILED(g_xa->CreateMasteringVoice(&g_master))) { Logf("sndrep: no mastering voice"); g_xa->Release(); g_xa = nullptr; return false; }
    g_xaFailed = false;
    Logf("sndrep: XAudio2 ready");
    return true;
}

float GameSeGain();
float MenuSe();

void Play(int rec, const std::shared_ptr<Clip>& clip) {
    if (rec < 0 || rec >= 6 || !EnsureAudio()) return;
    Voice& vc = g_voice[rec];
    if (vc.v && memcmp(&vc.fmt, &clip->fmt, sizeof(WAVEFORMATEX)) != 0) { vc.v->DestroyVoice(); vc.v = nullptr; }
    if (!vc.v) {
        if (FAILED(g_xa->CreateSourceVoice(&vc.v, &clip->fmt))) { vc.v = nullptr; return; }
        vc.fmt = clip->fmt;
    }
    vc.v->Stop();
    vc.v->FlushSourceBuffers();
    XAUDIO2_BUFFER b{};
    b.AudioBytes = UINT32(clip->data.size());
    b.pAudioData = clip->data.data();
    b.Flags = XAUDIO2_END_OF_STREAM;
    vc.playing = clip;   // keep the samples alive while queued (a later Invalidate doesn't free them)
    float gain = GameSeGain();       // follows the game's own effects volume (music::EffectsGain)
    vc.v->SetVolume(gain);
    static float lastLogged = -1.0f;
    if (gain != lastLogged) { lastLogged = gain; Logf("sndrep: replacement volume %.3f (the fight's effects volume; menu SE master %.3f)", gain, MenuSe()); }
    if (SUCCEEDED(vc.v->SubmitSourceBuffer(&b))) vc.v->Start();
}

template <class T> T Rd(uintptr_t a) { return *reinterpret_cast<const T*>(a); }

// The game's own volume settings (sSound, the manager the MvC2 sound commands go to): linear gains
// stored by the TotalMasterVol / SeMasterVol property setters (0 .. ~2.0, 1.0 = 0 dB).
constexpr uintptr_t kSoundMgrPtr = 0x142EBC010;
constexpr size_t kSeMasterVol = 0x3327C;
float GameSeGain() { return music::EffectsGain(); }
float MenuSe() {   // (the collection menus' effects volume: only for the log, to compare the two)
    __try {
        uintptr_t s = Rd<uintptr_t>(kSoundMgrPtr);
        if (!s) return 1.0f;
        return Rd<float>(s + kSeMasterVol);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 1.0f;
    }
}

// Reads what the original reads (character, side, remapped sound number). false = leave it to the game.
bool ReadSoundContext(uintptr_t obj, uint8_t* n, int* ch, int* side, uintptr_t* st) {
    __try {
        *ch = Rd<uint8_t>(obj + game::kCharId);
        *side = Rd<uint8_t>(obj + game::kCharSide) & 1;
        *st = Rd<uintptr_t>(game::kStatePtr);
        uintptr_t mode = Rd<uintptr_t>(game::kModePtr);
        if (*ch > 0x3A || !*st || !mode) return false;
        if (Rd<uint8_t>(mode + 0x45)) {   // the game's own per-character sound remap (as the original does)
            const uint8_t* t = Rd<const uint8_t*>(kRemapTable + uintptr_t(*ch) * 8);
            uint8_t v = t ? t[*n] : 0xFF;
            if (v == 0xFE) return false;   // the original plays nothing either
            if (v != 0xFF) *n = v;
        }
        if (!Rd<uint8_t>(mode + 0x43) && Rd<int32_t>(mode + 0x14) == 0x40) return false;   // game sounds off here
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The fighter record on this side with this character (the object itself, or the owner of an effect).
int FindRecord(uintptr_t st, uintptr_t obj, int ch, int side) {
    int rec = -1;
    for (int pick = 0; pick < 3; pick++) {
        int r = side + pick * 2;
        uintptr_t ra = st + game::kCharRecBase + size_t(r) * game::kSideBlockStride;
        if (ra == obj) return r;
        __try { if (rec < 0 && Rd<uint8_t>(ra + game::kRecCharId) == ch) rec = r; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return rec;
}

// Game thread. true = we played a replacement (skip the game's sound).
bool TryReplace(uintptr_t obj, uint8_t n) {
    int ch = 0, side = 0;
    uintptr_t st = 0;
    if (!ReadSoundContext(obj, &n, &ch, &side, &st)) return false;
    int rec = FindRecord(st, obj, ch, side);
    if (rec < 0) return false;
    std::string skin = skins::AssignedSkinName(rec, ch);
    if (skin.empty()) return false;
    std::string file = SkinFileName(skin);
    if (file.empty()) return false;
    LONG gen = g_gen;
    if (gen != g_haveGen) { g_clips.clear(); g_haveGen = gen; }
    wchar_t tail[64];
    swprintf_s(tail, L"\\%02X\\sounds\\", ch);
    std::wstring path = g_dir + tail + std::wstring(file.begin(), file.end());
    wchar_t nn[16];
    swprintf_s(nn, L"\\%02u.wav", unsigned(n));
    path += nn;
    auto it = g_clips.find(path);
    std::shared_ptr<Clip> clip = it != g_clips.end() ? it->second : (g_clips[path] = LoadWav(path));
    if (!clip) return false;
    Play(rec, clip);
    return true;
}

// Filler picks (Versus sub-modes with fewer than 3 fighters, vsel) stay silent: their voice when the mod
// enters them on the select screen would announce a character nobody picked.
bool FillerSound(uintptr_t obj) {
    if (vsel::TeamSize(0) >= 3 && vsel::TeamSize(1) >= 3) return false;
    __try {
        uintptr_t st = Rd<uintptr_t>(game::kStatePtr);
        if (!st) return false;
        int ch = Rd<uint8_t>(obj + game::kCharId), side = Rd<uint8_t>(obj + game::kCharSide) & 1;
        int rec = FindRecord(st, obj, ch, side);
        if (rec < 0) return false;
        return (rec - side) / 2 >= vsel::TeamSize(side);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void HookFighterSound(uintptr_t obj, uint8_t n) {
    if (FillerSound(obj)) { Logf("sndrep: filler sound %u muted", unsigned(n)); return; }
    if (TryReplace(obj, n)) return;
    g_orig(obj, n);
}

// ---- Every MvC2 sound effect: FUN_1408454B0(packed) -> sound queue op 8. packed: byte0 = 0xA9 + side
// (fixed 0xA9 for non-fighter banks), byte1 = bank (char id / 0x3C snd_comn / ...), byte2 = request,
// byte3 = channel.
constexpr uintptr_t kSeSend = 0x1408454B0;
constexpr uint8_t kSePrologue[14] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x8B, 0xC1, 0x8B, 0xD1};
using SeSendFn = uint64_t (*)(uint32_t packed);
SeSendFn g_seOrig = nullptr;

// Select-screen sounds (bank 0x3D, channel byte 01), measured in vanilla-style play (F9 Direct, 2026-11-20):
// P1 side: cursor move 145, hero chosen 146 + 157 (then 133 as the assist menu opens), assist confirmed
// 146 + 134 + 139. P2 side: 147, 148 + 158, 148 + 135 + 140. The party select plays the move / choose
// sounds itself the moment a player moves or locks (PlaySelectSound); the game's own copies, made later
// when the mod's feeder steps the hidden real cursor, are muted, as are all sounds of hidden filler picks
// and of assist turns the mod confirms itself.
constexpr uint32_t kSelectBank = 0x3D;
int g_mutedSe = 0;

// Side of a select sound by request number; -1 = shared (menu open 133, ...).
int SelectSoundSide(uint32_t req) {
    switch (req) {
    case 145: case 146: case 157: case 134: case 139: return 0;
    case 147: case 148: case 158: case 135: case 140: return 1;
    default: return -1;
    }
}

bool MuteSelectSound(uint32_t req) {
    int side = SelectSoundSide(req);
    if (side >= 0) return vsel::FillerTurn(side) || vsel::AutoTurn(side) || vsel::FeederBusy(side);
    return vsel::AutoPicking();
}

uint64_t HookSeSend(uint32_t packed) {
    if (((packed >> 8) & 0xFF) == kSelectBank && MuteSelectSound((packed >> 16) & 0xFF)) {
        if (g_mutedSe++ == 0) Logf("sndrep: muting the game's select sounds (feeder / fillers / auto turns)");
        return 0;
    }
    if (g_mutedSe && !vsel::AutoPicking()) { Logf("sndrep: %d select sounds muted", g_mutedSe); g_mutedSe = 0; }
    return g_seOrig(packed);
}

}  // namespace

void PlaySelectSound(int side, SelectSound kind) {
    if (!g_seOrig || side < 0 || side > 1) return;
    static int logged = 0;
    if (logged < 400) { logged++; Logf("sndrep: select sound side %d %s", side + 1, kind == SelectSound::Move ? "move" : "pick"); }
    // Both teams use the game's P1-side sounds (TheSplitScreenGuy 2026-11-22: everything after the left team's skins -
    // the P2-side set 147 / 148 + 158 - sounded quieter; the party select's cursors aren't left / right
    // players anyway).
    auto play = [](uint32_t req) { g_seOrig(0x01003DA9u | (req << 16)); };
    if (kind == SelectSound::Move) play(145);
    else { play(146); play(157); }
}

namespace {

// jmp [rip] detour over `len` prologue bytes (no RIP-relative code in them); returns the trampoline.
void* Detour(uintptr_t at, const uint8_t* prologue, size_t len, void* to) {
    uint8_t* fn = reinterpret_cast<uint8_t*>(at);
    if (len < 14 || memcmp(fn, prologue, len) != 0) return nullptr;
    uint8_t* tr = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tr) return nullptr;
    memcpy(tr, prologue, len);
    tr[len] = 0xFF; tr[len + 1] = 0x25; memset(tr + len + 2, 0, 4);
    uintptr_t back = at + len;
    memcpy(tr + len + 6, &back, 8);
    uint8_t patch[32] = {0xFF, 0x25, 0, 0, 0, 0};
    uintptr_t dst = reinterpret_cast<uintptr_t>(to);
    memcpy(patch + 6, &dst, 8);
    for (size_t i = 14; i < len; i++) patch[i] = 0x90;
    DWORD old;
    if (!VirtualProtect(fn, len, PAGE_EXECUTE_READWRITE, &old)) return nullptr;
    memcpy(fn, patch, len);
    VirtualProtect(fn, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, len);
    return tr;
}

}  // namespace

void SetDir(const std::wstring& paletteDir) { g_dir = paletteDir; }
float SeGain() { return GameSeGain(); }
void SetLog(void (*log)(const char*)) { g_log = log; }
void Invalidate() { InterlockedIncrement(&g_gen); }

std::string SkinFileName(const std::string& name) {
    std::string o;
    for (char c : name)
        if (isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '_' || c == '-') o += c;
    size_t a = o.find_first_not_of(' '), b = o.find_last_not_of(' ');
    o = a == std::string::npos ? "" : o.substr(a, b - a + 1);
    return o.substr(0, 40);
}

bool Install() {
    if (g_installed) return true;
    uint8_t* fn = reinterpret_cast<uint8_t*>(kFighterSound);
    // Before the exe has unpacked itself the bytes aren't there yet: the caller retries (polling thread).
    if (memcmp(fn, kPrologue, sizeof(kPrologue)) != 0) return false;
    g_installed = 1;
    // Trampoline: the 15 original bytes + jmp [rip] back to fn + 15.
    uint8_t* tr = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tr) return false;
    memcpy(tr, kPrologue, 15);
    tr[15] = 0xFF; tr[16] = 0x25; memset(tr + 17, 0, 4);
    uintptr_t back = kFighterSound + 15;
    memcpy(tr + 21, &back, 8);
    g_orig = reinterpret_cast<FighterSoundFn>(tr);
    // Patch: jmp [rip] -> HookFighterSound, then a nop for the 15th byte.
    uint8_t patch[15] = {0xFF, 0x25, 0, 0, 0, 0};
    uintptr_t to = reinterpret_cast<uintptr_t>(&HookFighterSound);
    memcpy(patch + 6, &to, 8);
    patch[14] = 0x90;
    DWORD old;
    if (!VirtualProtect(fn, sizeof(patch), PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(fn, patch, sizeof(patch));
    VirtualProtect(fn, sizeof(patch), old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, sizeof(patch));
    Logf("sndrep: fighter sound hook installed");
    g_seOrig = reinterpret_cast<SeSendFn>(Detour(kSeSend, kSePrologue, sizeof(kSePrologue), reinterpret_cast<void*>(&HookSeSend)));
    Logf(g_seOrig ? "sndrep: SE hook installed" : "sndrep: SE hook not installed (unexpected bytes)");
    return true;
}

}  // namespace sndrep
