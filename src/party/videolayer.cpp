#include "videolayer.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace videolayer {
namespace {

void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[300];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}
double QpcMs() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f);
    return double(t.QuadPart) * 1000.0 / double(f.QuadPart);
}

constexpr int kRing = 6, kTex = 3;                 // frames decoded ahead; textures taken in turn (one shown, one filling, one the last draws may still use)
constexpr uint64_t kMaxFile = 1ull << 30;
constexpr uint32_t kMaxJpeg = 4u << 20;
constexpr size_t kMaxFrames = 36000;
constexpr int kWarmTicks = 12;                     // the first frame is written this many times before the textures are shown (a new texture's first write can get lost)

enum : uint8_t { kFree, kDecoding, kReady, kUploading };
struct Frame { gfx::Image img; int64_t seq = -1; uint8_t state = kFree; };
struct Chunk { uint64_t at = 0; uint32_t size = 0; };

template <typename T> struct Com {                 // (released on every way out)
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
    T** operator&() { return &p; }
};

uint32_t U32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
uint16_t U16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return v; }
constexpr uint32_t CC(char a, char b, char c, char d) { return uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 | uint32_t(uint8_t(d)) << 24; }

}  // namespace

struct Clip {
    std::string name;
    Options opt;
    HANDLE file = INVALID_HANDLE_VALUE;
    uint64_t fileSize = 0;
    uint32_t w = 0, h = 0;
    double fps = 30;
    std::vector<Chunk> frames;                     // a repeated frame has its picture's chunk
    int64_t first = 0, from = 0, to = 0;           // frames: where it starts; the loop [from, to)
    gfx::Image poster;                             // the first shown frame, until the textures have it

    // worker <-> game thread (lock)
    SRWLOCK lock = SRWLOCK_INIT;
    HANDLE wake = nullptr;
    volatile LONG stop = 0;
    Frame ring[kRing];
    int64_t want = 0;                              // the frame the clock is at (counted on through loops)
    int decoded = 0, skipped = 0, bad = 0; double decMs = 0, decMax = 0;

    // game thread
    bool started = false, failed = false;
    uint32_t id[kTex] = {}; void* obj[kTex] = {};
    int warm = 0, back = 1, upSlot = -1; uint32_t upRow = 0;
    double clock = 0, lastTick = 0;
    int64_t shownSeq = 0;
    int ups = 0, late = 0, ticks = 0; double upMs = 0, upMax = 0, logAt = 0;

    volatile LONG tex = 0;                         // -> the draw thread: the id to draw (0 = not ready)

    ~Clip() {
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        if (wake) CloseHandle(wake);
    }
    // the film's frame for a running count
    int64_t Map(int64_t seq) const {
        const int64_t n = int64_t(frames.size());
        if (!opt.loop) return std::min(seq, n - 1);
        return seq < to ? seq : from + (seq - from) % (to - from);
    }
};

namespace {

bool ReadAt(const Clip& c, uint64_t at, void* out, uint32_t n) {
    if (at > c.fileSize || n > c.fileSize - at) return false;
    OVERLAPPED o{};
    o.Offset = DWORD(at); o.OffsetHigh = DWORD(at >> 32);
    DWORD got = 0;
    return ReadFile(c.file, out, n, &got, &o) && got == n;
}

// The AVI's header and frame list. Every size and offset in the file is checked against the file before it is used.
bool ReadIndex(Clip* c, const char** why) {
    uint8_t b[64];
    *why = "not an AVI file";
    if (!ReadAt(*c, 0, b, 12) || U32(b) != CC('R', 'I', 'F', 'F') || U32(b + 8) != CC('A', 'V', 'I', ' ')) return false;
    int stream = -1, nStreams = 0;
    uint64_t moviAt = 0, moviEnd = 0, idxAt = 0; uint32_t idxSize = 0;
    uint64_t at = 12;
    for (int guard = 0; guard < 4096 && at + 8 <= c->fileSize; guard++) {
        if (!ReadAt(*c, at, b, 8)) break;
        const uint32_t id = U32(b), size = U32(b + 4);
        const uint64_t body = at + 8, end = std::min(c->fileSize, body + size);
        if (id == CC('L', 'I', 'S', 'T')) {
            if (end < body + 4 || !ReadAt(*c, body, b, 4)) break;
            const uint32_t type = U32(b);
            if (type == CC('m', 'o', 'v', 'i')) { moviAt = body; moviEnd = end; }
            else if (type == CC('h', 'd', 'r', 'l') || type == CC('s', 't', 'r', 'l')) { at = body + 4; continue; }   // (its chunks are read as if they stood here)
        } else if (id == CC('s', 't', 'r', 'h')) {
            if (size >= 28 && ReadAt(*c, body, b, 28)) {
                if (stream < 0 && U32(b) == CC('v', 'i', 'd', 's')) {
                    stream = nStreams;
                    const uint32_t scale = U32(b + 20), rate = U32(b + 24);
                    c->fps = scale ? double(rate) / scale : 0;
                }
                nStreams++;
            }
        } else if (id == CC('s', 't', 'r', 'f') && stream >= 0 && stream == nStreams - 1) {
            if (size < 20 || !ReadAt(*c, body, b, 20)) return false;
            const int32_t w = int32_t(U32(b + 4)), h = int32_t(U32(b + 8));
            const uint32_t codec = U32(b + 16);
            if (codec != CC('M', 'J', 'P', 'G') && codec != CC('m', 'j', 'p', 'g')) { *why = "not Motion-JPEG"; return false; }
            if (w < 16 || h < 16 || w > int32_t(kMaxW) || h > int32_t(kMaxH)) { *why = "picture size not supported (up to 1920 x 1088)"; return false; }
            c->w = uint32_t(w); c->h = uint32_t(h);
        } else if (id == CC('i', 'd', 'x', '1')) { idxAt = body; idxSize = uint32_t(end - body); }
        at = body + size + (size & 1);
    }
    if (stream < 0 || !c->w || !moviAt) { *why = "no video in it"; return false; }
    if (!(c->fps >= 1.0 && c->fps <= 60.5)) { *why = "frame rate not supported (1 to 60)"; return false; }
    auto isVideo = [&](uint32_t id) {              // "00dc" / "00db" of our stream
        const int s = (int(id & 0xFF) - '0') * 10 + (int((id >> 8) & 0xFF) - '0');
        const uint32_t t = id >> 16;
        return s == stream && (t == (uint32_t('d') | uint32_t('c') << 8) || t == (uint32_t('d') | uint32_t('b') << 8));
    };
    bool ok = true;
    auto add = [&](uint64_t body, uint32_t size) {
        if (c->frames.size() >= kMaxFrames) { ok = false; return; }
        if (size == 0) { if (!c->frames.empty()) c->frames.push_back(c->frames.back()); return; }   // (an empty chunk: the picture before it again)
        if (size > kMaxJpeg || body > moviEnd || size > moviEnd - body) { ok = false; return; }
        c->frames.push_back({body, size});
    };
    if (idxAt && idxSize >= 16) {
        std::vector<uint8_t> ix(std::min<uint32_t>(idxSize / 16 * 16, uint32_t(kMaxFrames) * 16 * 4));
        if (ReadAt(*c, idxAt, ix.data(), uint32_t(ix.size()))) {
            uint64_t base = 0; bool based = false;
            for (size_t i = 0; i + 16 <= ix.size() && ok; i += 16) {
                const uint32_t id = U32(&ix[i]), off = U32(&ix[i + 8]), size = U32(&ix[i + 12]);
                if (!isVideo(id)) continue;
                if (!based) {                      // offsets count from "movi" or from the file's start: whichever finds the chunk
                    for (const uint64_t tryBase : {moviAt, uint64_t(0)})
                        if (!based && ReadAt(*c, tryBase + off, b, 8) && U32(b) == id) { base = tryBase; based = true; }
                    if (!based) break;
                }
                add(base + off + 8, size);
            }
        }
    }
    if (c->frames.empty() && ok) {                 // no usable index: chunk by chunk
        uint64_t p = moviAt + 4;
        for (size_t guard = 0; guard < kMaxFrames * 4 && p + 8 <= moviEnd && ok; guard++) {
            if (!ReadAt(*c, p, b, 8)) break;
            const uint32_t id = U32(b), size = U32(b + 4);
            if (id == CC('L', 'I', 'S', 'T')) { p += 12; continue; }   // ("rec " groups)
            if (isVideo(id)) { if (p + 8 + uint64_t(size) > moviEnd) break; add(p + 8, size); }   // (cut-off file: the frames up to there)
            p += 8 + uint64_t(size) + (size & 1);
        }
    }
    if (!ok) { *why = "damaged, or longer than 36000 frames"; return false; }
    if (c->frames.empty()) { *why = "no frames in it"; return false; }
    return true;
}

// One JPEG -> RGBA, exactly the film's size (a frame that says another size is refused before any of it is decoded).
bool DecodeJpeg(IWICImagingFactory* f, std::vector<uint8_t>& data, uint32_t size, uint32_t w, uint32_t h, gfx::Image* out) {
    Com<IWICStream> st; Com<IWICBitmapDecoder> dec; Com<IWICBitmapFrameDecode> fr; Com<IWICFormatConverter> cv;
    if (FAILED(f->CreateStream(&st)) || FAILED(st->InitializeFromMemory(data.data(), size))) return false;
    if (FAILED(f->CreateDecoder(GUID_ContainerFormatJpeg, nullptr, &dec)) || FAILED(dec->Initialize(st.p, WICDecodeMetadataCacheOnDemand))) return false;
    if (FAILED(dec->GetFrame(0, &fr))) return false;
    UINT fw = 0, fh = 0;
    if (FAILED(fr->GetSize(&fw, &fh)) || fw != w || fh != h) return false;
    if (FAILED(f->CreateFormatConverter(&cv)) ||
        FAILED(cv->Initialize(fr.p, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return false;
    out->width = w; out->height = h;
    out->px.resize(size_t(w) * h);
    return SUCCEEDED(cv->CopyPixels(nullptr, w * 4, UINT(out->px.size() * 4), reinterpret_cast<BYTE*>(out->px.data())));
}
bool ReadFrame(const Clip& c, IWICImagingFactory* f, std::vector<uint8_t>& buf, int64_t frame, gfx::Image* out) {
    const Chunk& k = c.frames[size_t(frame)];
    if (buf.size() < k.size) buf.resize(k.size);
    return ReadAt(c, k.at, buf.data(), k.size) && DecodeJpeg(f, buf, k.size, c.w, c.h, out);
}

void Play(Clip& c, IWICImagingFactory* f) {
    std::vector<uint8_t> buf;
    int64_t next = c.first + 1;
    uint64_t lastAt = c.frames[size_t(c.Map(c.first))].at;   // the picture decoded last (a repeat isn't decoded again)
    int badRow = 0;
    while (!c.stop) {
        int slot = -1;
        AcquireSRWLockExclusive(&c.lock);
        if (next < c.want) { c.skipped += int(c.want - next); next = c.want; }   // behind: straight to the frame due now
        if (c.opt.loop || next < int64_t(c.frames.size()))
            for (int i = 0; i < kRing && slot < 0; i++) if (c.ring[i].state == kFree) { slot = i; c.ring[i].state = kDecoding; }
        ReleaseSRWLockExclusive(&c.lock);
        if (slot < 0) { WaitForSingleObject(c.wake, 100); continue; }
        const int64_t fr = c.Map(next);
        bool got = false;
        double ms = 0;
        if (c.frames[size_t(fr)].at != lastAt) {
            const double t0 = QpcMs();
            got = ReadFrame(c, f, buf, fr, &c.ring[slot].img);
            ms = QpcMs() - t0;
            if (got) { lastAt = c.frames[size_t(fr)].at; badRow = 0; } else badRow++;
        } else if (c.to - c.from <= 1 && c.opt.loop) Sleep(50);   // (a one-frame loop)
        AcquireSRWLockExclusive(&c.lock);
        c.ring[slot].seq = next; c.ring[slot].state = got ? kReady : kFree;
        if (got) { c.decoded++; c.decMs += ms; c.decMax = std::max(c.decMax, ms); } else if (badRow) c.bad++;
        // a run of repeats must not race ahead of the clock
        const bool ahead = !got && next > c.want + int64_t(c.fps);
        ReleaseSRWLockExclusive(&c.lock);
        if (ahead) WaitForSingleObject(c.wake, 100);
        next++;
        if (badRow >= 30) { Logf("video: %s: 30 frames in a row could not be read, the last picture stays", c.name.c_str()); return; }
    }
}
DWORD WINAPI Worker(void* arg) {
    const std::unique_ptr<ClipPtr> keep(static_cast<ClipPtr*>(arg));   // the clip lives as long as its worker
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Com<IWICImagingFactory> f;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) {
            try { Play(**keep, f.p); } catch (...) { Logf("video: %s: out of memory, the last picture stays", (*keep)->name.c_str()); }
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return 0;
}

std::vector<ClipPtr>& Active() { static auto* v = new std::vector<ClipPtr>(); return *v; }   // (never destroyed: no work at process exit)
uint32_t g_scratch = 0;

void Stop(Clip& c) {
    InterlockedExchange(&c.tex, 0);
    InterlockedExchange(&c.stop, 1);
    if (c.wake) SetEvent(c.wake);
    for (int i = 0; i < kTex; i++) if (c.obj[i]) { gfx::QueueExtRelease(c.id[i]); c.obj[i] = nullptr; }
}

// Textures made one a tick, each filled with the first frame a few times; true when all of them are good to show.
bool WarmUp(Clip& c) {
    const int k = c.warm % kTex;
    if (!c.obj[k]) {
        c.obj[k] = gfx::CreateLoose(c.w, c.h, g_scratch);
        if (!c.obj[k]) { if (c.warm > 60) { c.failed = true; Logf("video: %s: no texture, its still picture stays", c.name.c_str()); } c.warm += kTex; return false; }
        gfx::SetExt(c.id[k], c.obj[k]);
    }
    const bool ok = gfx::Write(c.obj[k], c.poster);
    if (++c.warm < kWarmTicks) return false;
    for (void* o : c.obj) if (!o) return false;
    if (!ok) { c.failed = true; Logf("video: %s: its texture can't be written, its still picture stays", c.name.c_str()); return false; }
    c.poster = gfx::Image();
    InterlockedExchange(&c.tex, LONG(c.id[0]));
    return true;
}

void TickClip(Clip& c, double now) {
    if (!c.started || c.failed) return;
    if (!c.tex) { if (WarmUp(c)) c.lastTick = now; return; }
    // the film's time: real time between game steps; a long gap is a pause (or a hitch) and doesn't count
    const double dt = now - c.lastTick;
    c.lastTick = now;
    if (dt > 0 && dt < 200) c.clock += dt / 1000.0 * c.opt.speed;
    const int64_t want = c.first + int64_t(c.clock * c.fps);
    const double t0 = QpcMs();
    bool freed = false;
    AcquireSRWLockExclusive(&c.lock);
    c.want = want;
    if (c.upSlot < 0) {                            // the newest frame that is due; older ones are let go
        for (int i = 0; i < kRing; i++) {
            Frame& r = c.ring[i];
            if (r.state != kReady || r.seq > want) continue;
            if (c.upSlot >= 0) {
                Frame& o = c.ring[c.upSlot];
                if (o.seq > r.seq) { r.state = kFree; freed = true; continue; }
                o.state = kFree; freed = true;
            }
            c.upSlot = i;
        }
        if (c.upSlot >= 0) { c.ring[c.upSlot].state = kUploading; c.upRow = 0; }
    }
    ReleaseSRWLockExclusive(&c.lock);
    if (c.upSlot >= 0) {                           // a film of up to 30 frames a second is sent in two halves, one a step
        const Frame& r = c.ring[c.upSlot];
        const uint32_t rows = c.fps * c.opt.speed <= 31.0 ? (c.h + 1) / 2 : c.h;
        const uint32_t n = gfx::WriteRows(c.obj[c.back], r.img, c.upRow, rows);
        const bool done = n == gfx::kWriteFailed || n >= c.h;
        if (done) {
            if (n != gfx::kWriteFailed) {
                InterlockedExchange(&c.tex, LONG(c.id[c.back]));
                c.back = (c.back + 1) % kTex;
                c.shownSeq = r.seq;
                c.ups++;
            }
            AcquireSRWLockExclusive(&c.lock);
            c.ring[c.upSlot].state = kFree;
            ReleaseSRWLockExclusive(&c.lock);
            c.upSlot = -1; freed = true;
        } else c.upRow = n;
        const double ms = QpcMs() - t0;
        c.upMs += ms; c.upMax = std::max(c.upMax, ms);
    }
    if (freed) SetEvent(c.wake);
    c.ticks++;
    if (!c.logAt) c.logAt = now;
    if (now - c.logAt >= 10000) {
        AcquireSRWLockExclusive(&c.lock);
        const int dec = c.decoded, skip = c.skipped, bad = c.bad; const double dm = c.decMs, dx = c.decMax;
        c.decoded = c.skipped = c.bad = 0; c.decMs = c.decMax = 0;
        ReleaseSRWLockExclusive(&c.lock);
        Logf("video: %s: %.1f s in, %d pictures shown in %.1f s, %d skipped, %d unreadable | worker %.1f ms a picture (max %.1f) | game thread %.2f ms a step (max %.2f)",
             c.name.c_str(), c.clock, c.ups, (now - c.logAt) / 1000.0, skip, bad, dec ? dm / dec : 0.0, dx, c.upMs / std::max(1, c.ticks), c.upMax);
        c.ups = c.ticks = 0; c.upMs = c.upMax = 0; c.logAt = now;
    }
}

}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }

bool ValidFile(const std::string& s) {
    if (s.size() < 5 || s.size() > 64 || s[0] == '.' || s.find("..") != std::string::npos) return false;
    for (char c : s) if (!(isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.')) return false;
    return _stricmp(s.c_str() + s.size() - 4, ".avi") == 0;
}

ClipPtr Open(const std::wstring& path, const Options& opt, gfx::Image* first) {
    auto c = std::make_shared<Clip>();
    const size_t cut = path.find_last_of(L"\\/");
    for (wchar_t ch : cut == std::wstring::npos ? path : path.substr(cut + 1)) c->name += char(ch < 128 ? ch : '?');
    c->opt = opt;
    c->opt.speed = std::max(0.05f, std::min(4.f, opt.speed));
    const char* why = "can't be opened";
    c->file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    LARGE_INTEGER size{};
    bool ok = c->file != INVALID_HANDLE_VALUE && GetFileSizeEx(c->file, &size);
    if (ok && uint64_t(size.QuadPart) > kMaxFile) { ok = false; why = "bigger than 1 GB"; }
    c->fileSize = uint64_t(size.QuadPart);
    c->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    try {
        ok = ok && c->wake && ReadIndex(c.get(), &why);
        if (ok) {
            const int64_t n = int64_t(c->frames.size());
            auto at = [&](float s) { return std::max<int64_t>(0, std::min(n, int64_t(std::lround(double(std::max(0.f, s)) * c->fps)))); };
            c->from = at(opt.loopFrom); c->to = opt.loopTo > 0.f ? at(opt.loopTo) : n;
            if (c->to <= c->from) { c->from = 0; c->to = n; }
            c->first = c->want = std::min(at(opt.start), n - 1);
            Com<IWICImagingFactory> f;
            std::vector<uint8_t> buf;
            why = "its first picture can't be read";
            ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
                 ReadFrame(*c, f.p, buf, c->Map(c->first), &c->poster);
        }
    } catch (...) { ok = false; why = "out of memory"; }
    if (SUCCEEDED(co)) CoUninitialize();
    if (!ok) { Logf("video: %s: %s - the still picture is used", c->name.c_str(), why); return nullptr; }
    if (first) *first = c->poster;
    Logf("video: %s: %ux%u, %.2f frames a second, %.1f s, %.1f MB%s", c->name.c_str(), c->w, c->h, c->fps, c->frames.size() / c->fps,
         double(c->fileSize) / 1048576.0, c->opt.loop ? "" : ", plays once");
    return c;
}

void SetActive(const std::vector<ClipPtr>& clips, uint32_t (*reserve)(size_t n), uint32_t scratch) {
    std::vector<ClipPtr>& act = Active();
    g_scratch = scratch;
    for (const ClipPtr& c : act) if (std::find(clips.begin(), clips.end(), c) == clips.end()) Stop(*c);
    double rate = 0;
    int n = 0;
    std::vector<ClipPtr> now;
    for (const ClipPtr& c : clips) {
        if (!c || std::find(now.begin(), now.end(), c) != now.end()) continue;
        now.push_back(c);
        if (c->started) { n++; rate += c->w * double(c->h) * c->fps * c->opt.speed; continue; }
        const double r = c->w * double(c->h) * c->fps * c->opt.speed;
        if (n >= kMaxClips || rate + r > kMaxPixelRate) { Logf("video: %s: too much video on this stage, its still picture stays", c->name.c_str()); continue; }
        if (c->stop || !gfx::InstallExt()) continue;
        const uint32_t id = reserve(kTex);
        for (int i = 0; i < kTex; i++) c->id[i] = id + uint32_t(i);
        auto* arg = new ClipPtr(c);
        const HANDLE t = CreateThread(nullptr, 0, Worker, arg, 0, nullptr);
        if (!t) { delete arg; continue; }
        // (normal priority: below it, a processor kept busy by other programs held a film still for seconds, 2026-12-25)
        CloseHandle(t);
        c->started = true;
        n++; rate += r;
    }
    act = std::move(now);
}

void Tick() {
    if (Active().empty()) return;
    const double now = QpcMs();
    for (const ClipPtr& c : Active()) TickClip(*c, now);
}

bool Now(const Clip& c, uint32_t* tex, uint32_t* w, uint32_t* h) {
    const LONG t = c.tex;
    if (!t) return false;
    *tex = uint32_t(t); *w = c.w; *h = c.h;
    return true;
}

}  // namespace videolayer
