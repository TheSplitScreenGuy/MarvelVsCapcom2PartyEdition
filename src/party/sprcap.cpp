#include "sprcap.h"
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>
#include "game.h"
#include "logdir.h"

namespace sprcap {
namespace {

constexpr int kMaxTile = 0x400;
constexpr float kPxX = 192.f, kPxY = 112.f;   // texels per NDC unit (32-texel tile = 0.1667 x 0.2857 NDC)

uint8_t g_tile[kMaxTile][0x200];
bool g_tileValid[kMaxTile];
bool g_request = false;
std::wstring g_dir;
void (*g_log)(const char*) = nullptr;

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}

struct Quad {
    int tile, pal;
    float x0, y0, x1, y1;   // NDC corners (v0 = top-left, v3 = bottom-right)
    float u0, v0, u1, v1;
};
std::vector<Quad> g_quads[2];

// PowerVR twiddle (Morton) index for a 32x32 texture: x/y bits interleaved, y in the low bit.
int Twiddle(int x, int y) {
    int r = 0;
    for (int b = 0; b < 5; b++) r |= ((y >> b) & 1) << (2 * b) | ((x >> b) & 1) << (2 * b + 1);
    return r;
}

int TilePixel(int tile, int x, int y) {
    int i = Twiddle(x, y);
    uint8_t b = g_tile[tile][i >> 1];
    return (i & 1) ? (b >> 4) : (b & 0xF);
}

bool ReadPalette(int pal, gfx::Image* out) {
    __try {
        uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
        if (!app || pal <= 0) return false;
        int bank = *reinterpret_cast<int*>(app + 0xD8D00) != 0 ? 0x40 : 0;
        void* obj = *reinterpret_cast<void**>(app + 0xD8500 + ((pal - 1 + bank) & 0xFF) * 8);
        return obj && gfx::Read(obj, out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Collects this frame's fighter tile quads, split by screen half.
bool CollectQuads() {
    std::vector<Quad>* side = g_quads;
    side[0].clear(); side[1].clear();
    __try {
        uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
        if (!app) return false;
        auto* p = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            uint32_t kind = h[0], size = h[1], tex = h[3];
            if (kind == 0x4000 && size == 0x70 && (tex & 0xFFFF) >= 0x10 && (tex & 0xFFFF) < kMaxTile && (tex >> 16)) {
                auto* d = reinterpret_cast<float*>(p + 0x18);
                Quad q{int(tex & 0xFFFF), int(tex >> 16), d[0], d[1], d[21], d[22], d[3], d[4], d[24], d[25]};
                side[(q.x0 + q.x1) * 0.5f < 0 ? 0 : 1].push_back(q);
            }
            p += size + 0x18;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

struct Frame {
    gfx::Image img;
    int gx = 0, gy = 0;      // image origin on the global texel grid
    uint64_t hash = 0;
};

// Composes a fighter's quads at texel scale. Returns false if nothing drawable.
bool Compose(const std::vector<Quad>& qs, Frame* out) {
    if (qs.empty()) return false;
    auto px = [](float x) { return (x + 1.f) * kPxX; };
    auto py = [](float y) { return (1.f - y) * kPxY; };
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (auto& q : qs) {
        minx = std::min({minx, px(q.x0), px(q.x1)}); maxx = std::max({maxx, px(q.x0), px(q.x1)});
        miny = std::min({miny, py(q.y0), py(q.y1)}); maxy = std::max({maxy, py(q.y0), py(q.y1)});
    }
    int gx = int(std::floor(minx + 0.5f)), gy = int(std::floor(miny + 0.5f));
    int W = int(std::floor(maxx + 0.5f)) - gx, H = int(std::floor(maxy + 0.5f)) - gy;
    if (W <= 0 || H <= 0 || W > 256 || H > 256) return false;
    gfx::Image img;
    img.width = W; img.height = H;
    img.px.assign(size_t(W) * H, 0);
    int pals[8], np = 0;
    gfx::Image palImg[8];
    for (auto& q : qs) {
        int slot = -1;
        for (int i = 0; i < np; i++) if (pals[i] == q.pal) slot = i;
        if (slot < 0 && np < 8) { pals[np] = q.pal; slot = np++; if (!ReadPalette(q.pal, &palImg[slot])) palImg[slot].px.clear(); }
        if (slot < 0 || !g_tileValid[q.tile] || palImg[slot].px.empty()) continue;
        const gfx::Image& pi = palImg[slot];
        float ax = px(q.x0), bx = px(q.x1), ay = py(q.y0), by = py(q.y1);
        int ix0 = int(std::floor(std::min(ax, bx) + 0.5f)), ix1 = int(std::floor(std::max(ax, bx) + 0.5f));
        int iy0 = int(std::floor(std::min(ay, by) + 0.5f)), iy1 = int(std::floor(std::max(ay, by) + 0.5f));
        for (int y = iy0; y < iy1; y++)
            for (int x = ix0; x < ix1; x++) {
                float tx = (x + 0.5f - ax) / (bx - ax), ty = (y + 0.5f - ay) / (by - ay);
                if (tx < 0 || tx >= 1 || ty < 0 || ty >= 1) continue;
                float u = q.u0 + tx * (q.u1 - q.u0), v = q.v0 + ty * (q.v1 - q.v0);
                int idx = TilePixel(q.tile, std::clamp(int(u * 32.f), 0, 31), std::clamp(int(v * 32.f), 0, 31));
                if (idx == 0) continue;
                int dx = x - gx, dy = y - gy;
                if (dx >= 0 && dy >= 0 && dx < W && dy < H && idx < int(pi.px.size()))
                    img.px[size_t(dy) * W + dx] = pi.px[idx] | 0xFF000000u;
            }
    }
    // Trim to the visible pixels (tile quads can extend past the drawn sprite, e.g. below the feet).
    int tx0 = W, ty0 = H, tx1 = -1, ty1 = -1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (img.px[size_t(y) * W + x]) { tx0 = std::min(tx0, x); tx1 = std::max(tx1, x); ty0 = std::min(ty0, y); ty1 = std::max(ty1, y); }
    if (tx1 < 0) return false;
    if (tx0 > 0 || ty0 > 0 || tx1 < W - 1 || ty1 < H - 1) {
        gfx::Image t;
        t.width = tx1 - tx0 + 1; t.height = ty1 - ty0 + 1;
        t.px.resize(size_t(t.width) * t.height);
        for (uint32_t y = 0; y < t.height; y++)
            memcpy(&t.px[size_t(y) * t.width], &img.px[size_t(y + ty0) * W + tx0], t.width * 4);
        img = std::move(t);
        gx += tx0; gy += ty0;
        W = int(img.width); H = int(img.height);
    }
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
    mix(W); mix(H);
    for (uint32_t p : img.px) mix(p);
    out->img = std::move(img);
    out->gx = gx; out->gy = gy; out->hash = h;
    return true;
}

// ---- Idle cache ------------------------------------------------------------------------------------
std::map<int, Idle> g_idle;          // loaded / captured
std::map<int, bool> g_missing;       // chars with no cache file (checked)

std::wstring IdlePath(int ch) {
    wchar_t name[32];
    swprintf_s(name, L"\\%02X.idl", ch & 0xFF);
    return g_dir + name;
}

// File "IDL2": u32 magic, facesRight, frames, seqLen; per step {u8 frame; i16 ax, ay} (5 bytes, packed);
// per frame {u32 w, h; u32 rgba[w*h]}.
// (Old "IDL1": u32 magic, facesRight, frames, seqLen; u8 seq[seqLen]; per frame {u32 w, h; i32 ax, ay; rgba}
//  with the anchor per frame; still loaded.)
constexpr uint32_t kIdl1 = 0x314C4449u, kIdl2 = 0x324C4449u;

bool SaveIdle(int ch, const Idle& id) {
    if (g_dir.empty()) return false;
    CreateDirectoryW(g_dir.substr(0, g_dir.find_last_of(L'\\')).c_str(), nullptr);
    CreateDirectoryW(g_dir.c_str(), nullptr);
    FILE* f = nullptr;
    if (_wfopen_s(&f, IdlePath(ch).c_str(), L"wb") || !f) return false;
    uint32_t hdr[4] = {kIdl2, id.facesRight ? 1u : 0u, uint32_t(id.frames.size()), uint32_t(id.seq.size())};
    fwrite(hdr, 4, 4, f);
    for (size_t i = 0; i < id.seq.size(); i++) {
        uint8_t b[5] = {id.seq[i]};
        int16_t ax = int16_t(id.ax[i]), ay = int16_t(id.ay[i]);
        memcpy(b + 1, &ax, 2); memcpy(b + 3, &ay, 2);
        fwrite(b, 1, 5, f);
    }
    for (auto& fr : id.frames) {
        uint32_t fh[2] = {fr.width, fr.height};
        fwrite(fh, 4, 2, f);
        fwrite(fr.px.data(), 4, fr.px.size(), f);
    }
    fclose(f);
    return true;
}

bool ReadImage(FILE* f, uint32_t w, uint32_t h, gfx::Image* img) {
    if (w == 0 || h == 0 || w > 256 || h > 256) return false;
    img->width = w; img->height = h;
    img->px.resize(size_t(w) * h);
    return fread(img->px.data(), 4, img->px.size(), f) == img->px.size();
}

bool LoadIdle(int ch, Idle* id) {
    FILE* f = nullptr;
    if (g_dir.empty() || _wfopen_s(&f, IdlePath(ch).c_str(), L"rb") || !f) return false;
    bool ok = false;
    uint32_t hdr[4];
    if (fread(hdr, 4, 4, f) == 4 && (hdr[0] == kIdl1 || hdr[0] == kIdl2) && hdr[2] > 0 && hdr[2] <= 255 &&
        hdr[3] > 0 && hdr[3] <= 2048) {
        id->facesRight = hdr[1] != 0;
        uint32_t nf = hdr[2], ns = hdr[3];
        ok = true;
        if (hdr[0] == kIdl2) {
            for (uint32_t i = 0; i < ns && ok; i++) {
                uint8_t b[5];
                if (fread(b, 1, 5, f) != 5) { ok = false; break; }
                int16_t ax, ay; memcpy(&ax, b + 1, 2); memcpy(&ay, b + 3, 2);
                id->seq.push_back(b[0]); id->ax.push_back(ax); id->ay.push_back(ay);
            }
            for (uint32_t i = 0; i < nf && ok; i++) {
                uint32_t fh[2]; gfx::Image img;
                ok = fread(fh, 4, 2, f) == 2 && ReadImage(f, fh[0], fh[1], &img);
                if (ok) id->frames.push_back(std::move(img));
            }
        } else {
            std::vector<uint8_t> seq(ns);
            std::vector<int> fax, fay;
            ok = fread(seq.data(), 1, ns, f) == ns;
            for (uint32_t i = 0; i < nf && ok; i++) {
                int32_t fh[4]; gfx::Image img;
                ok = fread(fh, 4, 4, f) == 4 && ReadImage(f, fh[0], fh[1], &img);
                if (ok) { id->frames.push_back(std::move(img)); fax.push_back(fh[2]); fay.push_back(fh[3]); }
            }
            for (uint8_t s : seq) {
                if (s >= fax.size()) { ok = false; break; }
                id->seq.push_back(s); id->ax.push_back(fax[s]); id->ay.push_back(fay[s]);
            }
        }
        for (uint8_t s : id->seq) if (s >= id->frames.size()) ok = false;
    }
    fclose(f);
    id->ok = ok && !id->seq.empty();
    return id->ok;
}

// ---- Capture --------------------------------------------------------------------------------------
constexpr int kSettleFrames = 90;     // fight frames before recording may start
constexpr int kStillFrames = 1;       // (no stillness wait: idle sway moves the outline)
constexpr int kRecordFrames = 480;    // ~8 s

// Images are deduped by content; a "pose" = image + position (idles often bob without changing image).
struct Pose { int img, gx, gy; };
constexpr size_t kMaxImages = 128, kMaxPoses = 512;

struct Capture {
    int ch = -1;
    int fightFrames = 0, still = 0, cooldown = 0;
    float lastCx = 0;
    bool recording = false;
    std::vector<Frame> unique;       // distinct images
    std::vector<Pose> poses;
    std::vector<int> seq;            // pose index per recorded frame
    float startCx = 0;
};
Capture g_cap[2];

void Finish(int side, Capture& c) {
    {   // Diagnostics: the sequence as runs "frame x count".
        std::string runs;
        for (size_t i = 0; i < c.seq.size();) {
            size_t j = i;
            while (j < c.seq.size() && c.seq[j] == c.seq[i]) j++;
            char b[16]; snprintf(b, sizeof(b), "%d*%d ", c.seq[i], int(j - i));
            runs += b;
            i = j;
        }
        Logf("sprcap: char 0x%02X runs: %.200s", c.ch, runs.c_str());
    }
    // Runs of identical frames; hold times jitter (5/6 game frames) with render timing, so the loop is
    // found on the run list: the shortest block of runs that repeats back to back anywhere (skipping the
    // first, possibly truncated run). Hold times are averaged over the two repeats.
    struct Run { int frame, len; };
    std::vector<Run> runs;
    for (size_t i = 0; i < c.seq.size();) {
        size_t j = i;
        while (j < c.seq.size() && c.seq[j] == c.seq[i]) j++;
        runs.push_back({c.seq[i], int(j - i)});
        i = j;
    }
    int R = int(runs.size()), period = 0, start = 0;
    for (int p = 2; p * 2 + 1 <= R && !period; p++)
        for (int s = 1; s + 2 * p <= R && !period; s++) {
            bool ok = true;
            for (int k = 0; k < p && ok; k++) ok = runs[s + k].frame == runs[s + p + k].frame;
            if (ok) { period = p; start = s; }
        }
    std::vector<int> cycle;   // pose per game frame
    if (period) {
        for (int k = 0; k < period; k++) {
            int len = int(std::lround((runs[start + k].len + runs[start + period + k].len) * 0.5));
            for (int t = 0; t < std::max(1, len); t++) cycle.push_back(runs[start + k].frame);
        }
    } else {
        cycle = c.seq;
    }
    // Keep only the images the cycle uses (re-indexed); anchors per step from each pose's position.
    std::vector<int> remap(c.unique.size(), -1);
    Idle id;
    id.facesRight = side == 0;
    int oy = -100000;
    for (int s : cycle) {
        const Pose& p = c.poses[s];
        oy = std::max(oy, p.gy + int(c.unique[p.img].img.height));   // feet line
    }
    int ox = int(std::lround(c.startCx));
    for (int s : cycle) {
        const Pose& p = c.poses[s];
        if (remap[p.img] < 0) {
            remap[p.img] = int(id.frames.size());
            id.frames.push_back(c.unique[p.img].img);
        }
        id.seq.push_back(uint8_t(remap[p.img]));
        id.ax.push_back(ox - p.gx);
        id.ay.push_back(oy - p.gy);
    }
    id.ok = true;
    bool saved = SaveIdle(c.ch, id);
    Logf("sprcap: idle of char 0x%02X captured (side %d): %d frames, cycle %d (period %d)%s", c.ch, side + 1,
         int(id.frames.size()), int(id.seq.size()), period, saved ? ", saved" : ", NOT saved");
    g_idle[c.ch] = std::move(id);
    g_missing.erase(c.ch);
}

bool NeedsCapture(int ch) {
    if (ch < 0) return false;
    if (g_idle.count(ch)) return false;
    Idle tmp;
    if (LoadIdle(ch, &tmp)) { g_idle[ch] = std::move(tmp); return false; }
    return true;
}

void StepCapture(int side, bool fight, int ch) {
    Capture& c = g_cap[side];
    if (!fight || ch != c.ch) {
        c = Capture{};
        c.ch = fight ? ch : -1;
        return;
    }
    c.fightFrames++;
    if (c.cooldown > 0) { c.cooldown--; return; }
    if (!c.recording && (c.fightFrames < kSettleFrames || !NeedsCapture(ch))) return;
    Frame f;
    if (!Compose(g_quads[side], &f)) { c.still = 0; return; }
    float cx = f.gx + f.img.width * 0.5f;
    if (!c.recording) {
        c.still++;
        c.lastCx = cx;
        if (c.still >= kStillFrames) { c.recording = true; c.startCx = cx; c.unique.clear(); c.poses.clear(); c.seq.clear(); }
        return;
    }
    if (std::fabs(cx - c.startCx) > 24.f) {   // walked / jumped: try again later
        Logf("sprcap: char 0x%02X moved during idle capture, retrying later", ch);
        c.recording = false; c.still = 0; c.cooldown = 120;
        return;
    }
    int img = -1;
    for (size_t i = 0; i < c.unique.size(); i++)
        if (c.unique[i].hash == f.hash && c.unique[i].img.width == f.img.width) { img = int(i); break; }
    int gx = f.gx, gy = f.gy;
    if (img < 0) {
        if (c.unique.size() >= kMaxImages) {
            // Very busy idles (vehicles, auras): keep what we have if it's at least a second long.
            if (c.seq.size() >= 60) { Logf("sprcap: char 0x%02X: image limit reached, keeping %zu frames", ch, c.seq.size()); Finish(side, c); c.recording = false; return; }
            c.recording = false; c.cooldown = 600; Logf("sprcap: char 0x%02X: too many distinct frames", ch); return;
        }
        img = int(c.unique.size());
        c.unique.push_back(std::move(f));
    }
    int pose = -1;
    for (size_t i = 0; i < c.poses.size(); i++)
        if (c.poses[i].img == img && c.poses[i].gx == gx && c.poses[i].gy == gy) { pose = int(i); break; }
    if (pose < 0) {
        if (c.poses.size() >= kMaxPoses) { c.recording = false; c.cooldown = 600; Logf("sprcap: char 0x%02X: too many poses", ch); return; }
        pose = int(c.poses.size());
        c.poses.push_back({img, gx, gy});
    }
    c.seq.push_back(pose);
    if (int(c.seq.size()) >= kRecordFrames) { Finish(side, c); c.recording = false; }
}

}  // namespace

void SetCacheDir(const std::wstring& dir) { g_dir = dir; }

void RequestDebugCapture() { g_request = true; }

const Idle* GetIdle(int ch) {
    if (ch < 0) return nullptr;
    auto it = g_idle.find(ch);
    if (it != g_idle.end()) return it->second.ok ? &it->second : nullptr;
    if (g_missing.count(ch)) return nullptr;
    Idle id;
    if (!LoadIdle(ch, &id)) { g_missing[ch] = true; return nullptr; }
    return &(g_idle[ch] = std::move(id));
}

void BeforeRender() {
    __try {
        uintptr_t mach = *reinterpret_cast<uintptr_t*>(game::kMachinePtr);
        if (!mach) return;
        auto* e = *reinterpret_cast<int**>(mach + 0x208);
        int count = *reinterpret_cast<int*>(mach + 0x210);
        if (!e) return;
        for (int i = 0; i < count && i < 4096; i++) {
            int type = e[0], id = e[1], w = e[2], h = e[3], fmt = e[4], size = e[5];
            if (type == 0 && w == 32 && h == 32 && fmt == 0x502 && size == 0x200 && id >= 0 && id < kMaxTile) {
                memcpy(g_tile[id], e + 6, 0x200);
                g_tileValid[id] = true;
            }
            e = reinterpret_cast<int*>(reinterpret_cast<uint8_t*>(e + 6) + size);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void AfterRender(bool fight, const int* pointChar, void (*log)(const char*)) {
    g_log = log;
    bool any = fight || g_request;
    if (!any) {
        StepCapture(0, false, -1);
        StepCapture(1, false, -1);
        return;
    }
    if (!CollectQuads()) return;
    for (int s = 0; s < 2; s++) StepCapture(s, fight, pointChar ? pointChar[s] : -1);
    if (g_request) {
        g_request = false;
        for (int s = 0; s < 2; s++) {
            Frame f;
            if (!Compose(g_quads[s], &f)) continue;
            wchar_t path[260];
            swprintf_s(path, L"%s\\spr_%s.bmp", partylog::Dir().c_str(), s == 0 ? L"left" : L"right");
            gfx::SaveBmp(path, f.img);
            Logf("sprcap: debug frame side %d: %zu quads, %ux%u", s + 1, g_quads[s].size(), f.img.width, f.img.height);
        }
    }
}

}  // namespace sprcap
