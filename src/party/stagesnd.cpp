#include "stagesnd.h"
#define NOMINMAX
#include <windows.h>
#include <xaudio2.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include "sndrep.h"

namespace stagesnd {
namespace {

void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[300];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}

// ---- files (16-bit PCM WAV), cached per path; nullptr cached for a bad / missing one (logged once)
struct Clip { WAVEFORMATEX fmt{}; std::vector<uint8_t> data; };
std::mutex g_mx;   // everything below
std::map<std::wstring, std::shared_ptr<Clip>> g_clips;

std::shared_ptr<Clip> LoadWav(const std::wstring& path) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return nullptr;
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && d.size() < 32u * 1024 * 1024) d.insert(d.end(), buf, buf + n);
    fclose(f);
    if (d.size() < 44 || memcmp(d.data(), "RIFF", 4) || memcmp(d.data() + 8, "WAVE", 4)) return nullptr;
    auto c = std::make_shared<Clip>();
    bool haveFmt = false;
    for (size_t p = 12; p + 8 <= d.size();) {
        uint32_t len;
        memcpy(&len, d.data() + p + 4, 4);
        const size_t body = p + 8, end = std::min(d.size(), body + size_t(len));
        if (!memcmp(d.data() + p, "fmt ", 4) && end - body >= 16) { memcpy(&c->fmt, d.data() + body, 16); c->fmt.cbSize = 0; haveFmt = true; }
        else if (!memcmp(d.data() + p, "data", 4)) c->data.assign(d.begin() + ptrdiff_t(body), d.begin() + ptrdiff_t(end));
        p = body + size_t(len) + (len & 1);
    }
    if (!haveFmt || c->fmt.wFormatTag != WAVE_FORMAT_PCM || c->fmt.wBitsPerSample != 16 || c->fmt.nChannels < 1 ||
        c->fmt.nChannels > 2 || c->data.empty() || c->fmt.nBlockAlign != c->fmt.nChannels * 2 || c->fmt.nSamplesPerSec < 1000 || c->fmt.nSamplesPerSec > 200000)   // (a broken header: division by 0)
        return nullptr;
    c->data.resize(c->data.size() - c->data.size() % c->fmt.nBlockAlign);
    return c;
}
std::shared_ptr<Clip> Get(const std::wstring& path) {   // (g_mx held)
    auto it = g_clips.find(path);
    if (it != g_clips.end()) return it->second;
    auto c = LoadWav(path);
    if (!c) Logf("stagesnd: can't play %ls (not found, or not a 16-bit PCM WAV)", path.c_str());
    else {
        const size_t s = path.find_last_of(L"\\/");
        Logf("stagesnd: loaded %ls (%.1f s)", path.c_str() + (s == std::wstring::npos ? 0 : s + 1),
             double(c->data.size()) / double(c->fmt.nAvgBytesPerSec ? c->fmt.nAvgBytesPerSec : 1));
    }
    g_clips[path] = c;
    return c;
}

// ---- XAudio2 (created on first use)
IXAudio2* g_xa = nullptr;
IXAudio2MasteringVoice* g_master = nullptr;
UINT32 g_outCh = 2;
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
    if (!create || FAILED(create(&g_xa, 0, XAUDIO2_DEFAULT_PROCESSOR)) || !g_xa) { Logf("stagesnd: XAudio2 not available"); g_xa = nullptr; return false; }
    if (FAILED(g_xa->CreateMasteringVoice(&g_master))) { Logf("stagesnd: no mastering voice"); g_xa->Release(); g_xa = nullptr; return false; }
    XAUDIO2_VOICE_DETAILS vd{};
    g_master->GetVoiceDetails(&vd);
    g_outCh = vd.InputChannels;
    g_xaFailed = false;
    Logf("stagesnd: ready (%u output channels)", g_outCh);
    return true;
}
// Pan a mono voice on a stereo (or wider: front left / right) output; equal power.
void Pan(IXAudio2SourceVoice* v, const WAVEFORMATEX& fmt, float pan) {
    if (fmt.nChannels != 1 || g_outCh < 2) return;
    pan = std::max(-1.f, std::min(1.f, pan));
    const float a = (pan + 1.f) * 0.7853982f;   // 0 .. pi/2
    float m[8] = {};
    m[0] = std::cos(a) * 1.4142f; m[1] = std::sin(a) * 1.4142f;   // (x sqrt 2: the middle stays at full level)
    m[0] = std::min(m[0], 1.f); m[1] = std::min(m[1], 1.f);
    v->SetOutputMatrix(g_master, 1, g_outCh, m);
}

// one-shots: a pool of voices (one format each), reused once idle
struct Shot { IXAudio2SourceVoice* v = nullptr; WAVEFORMATEX fmt{}; std::shared_ptr<Clip> clip; };
Shot g_shots[16];
// loops: by file
struct LoopV { IXAudio2SourceVoice* v = nullptr; std::shared_ptr<Clip> clip; float vol = 0.f; };
std::map<std::wstring, LoopV> g_loops;
DWORD g_lastStep = 0;
bool g_paused = false;
bool g_watch = false;

DWORD WINAPI PauseWatch(LPVOID) {   // the game stopped stepping (pause menu, window left): the loops wait
    for (;;) {
        Sleep(50);
        std::lock_guard<std::mutex> lk(g_mx);
        if (!g_paused && !g_loops.empty() && GetTickCount() - g_lastStep > 150) {
            for (auto& kv : g_loops) if (kv.second.v) kv.second.v->Stop();
            g_paused = true;
        }
    }
}

}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }

void Play(const std::wstring& path, float vol, float pan) {
    std::lock_guard<std::mutex> lk(g_mx);
    if (!EnsureAudio()) return;
    auto c = Get(path);
    if (!c) return;
    Shot* use = nullptr;
    for (Shot& s : g_shots) {   // an idle voice of this format, else an empty slot, else the first idle one
        if (!s.v) continue;
        XAUDIO2_VOICE_STATE st{};
        s.v->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        if (st.BuffersQueued == 0 && !memcmp(&s.fmt, &c->fmt, sizeof(WAVEFORMATEX))) { use = &s; break; }
    }
    if (!use) for (Shot& s : g_shots) if (!s.v) { use = &s; break; }
    if (!use)
        for (Shot& s : g_shots) {
            XAUDIO2_VOICE_STATE st{};
            s.v->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            if (st.BuffersQueued == 0) { s.v->DestroyVoice(); s.v = nullptr; use = &s; break; }
        }
    if (!use) return;   // 16 sounds at once already
    if (!use->v) {
        if (FAILED(g_xa->CreateSourceVoice(&use->v, &c->fmt))) { use->v = nullptr; return; }
        use->fmt = c->fmt;
    }
    use->clip = c;
    XAUDIO2_BUFFER b{};
    b.AudioBytes = UINT32(c->data.size());
    b.pAudioData = c->data.data();
    b.Flags = XAUDIO2_END_OF_STREAM;
    use->v->SetVolume(std::max(0.f, vol) * sndrep::SeGain());
    Pan(use->v, c->fmt, pan);
    if (SUCCEEDED(use->v->SubmitSourceBuffer(&b))) use->v->Start();
}

void SetLoops(const std::vector<std::pair<std::wstring, float>>& loops) {
    std::lock_guard<std::mutex> lk(g_mx);
    g_lastStep = GetTickCount();
    if (!g_watch) { g_watch = true; CloseHandle(CreateThread(nullptr, 0, PauseWatch, nullptr, 0, nullptr)); }
    if (loops.empty() && g_loops.empty()) return;
    if (!EnsureAudio()) return;
    const float gain = sndrep::SeGain();
    for (auto it = g_loops.begin(); it != g_loops.end();) {   // stop the ones no longer wanted
        bool want = false;
        for (const auto& l : loops) if (l.first == it->first && l.second > 0.001f) { want = true; break; }
        if (!want) { if (it->second.v) it->second.v->DestroyVoice(); it = g_loops.erase(it); }
        else ++it;
    }
    for (const auto& l : loops) {
        if (l.second <= 0.001f) continue;
        LoopV& L = g_loops[l.first];
        if (!L.v) {
            L.clip = Get(l.first);
            if (!L.clip || FAILED(g_xa->CreateSourceVoice(&L.v, &L.clip->fmt))) { L.v = nullptr; continue; }
            XAUDIO2_BUFFER b{};
            b.AudioBytes = UINT32(L.clip->data.size());
            b.pAudioData = L.clip->data.data();
            b.LoopCount = XAUDIO2_LOOP_INFINITE;
            L.v->SetVolume(0.f);
            if (FAILED(L.v->SubmitSourceBuffer(&b))) { L.v->DestroyVoice(); L.v = nullptr; continue; }
            if (!g_paused) L.v->Start();
        }
        if (L.vol != l.second * gain) { L.vol = l.second * gain; L.v->SetVolume(L.vol); }
    }
    if (g_paused) {   // stepping again
        for (auto& kv : g_loops) if (kv.second.v) kv.second.v->Start();
        g_paused = false;
    }
}

struct Set { std::map<std::wstring, std::shared_ptr<Clip>> clips; };
std::shared_ptr<Set> Read(const std::vector<std::wstring>& paths) {   // (no lock: the game thread never waits for the disk)
    auto s = std::make_shared<Set>();
    size_t bytes = 0;
    for (const std::wstring& p : paths) {
        if (s->clips.count(p)) continue;
        auto c = LoadWav(p);
        if (!c) continue;   // (Get tries again and logs it)
        bytes += c->data.size();
        s->clips[p] = c;
    }
    if (!s->clips.empty()) Logf("stagesnd: %zu sounds read ahead (%zu KB)", s->clips.size(), bytes / 1024);
    return s;
}
void Invalidate(const std::shared_ptr<Set>& with) {
    std::map<std::wstring, std::shared_ptr<Clip>> old;   // (freed after the lock; playing voices keep their own copy alive)
    std::lock_guard<std::mutex> lk(g_mx);
    old.swap(g_clips);
    if (with) g_clips = with->clips;
}

}  // namespace stagesnd
