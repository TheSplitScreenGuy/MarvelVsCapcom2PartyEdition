// The stage selector's thumbnails drawn on the player's PC (2026-12-19): thumb.png / thumb_plat.png / thumb_noplat.png
// can't ship any more (they are pictures of the game), so the installers draw them from each stage's own files, as
// the stage editor does (src\editor\index.html csThumbNow -> csDraw(canvas 512 x 384, {stageOnly: true}); the top 3/4
// scaled to 256 x 144). This is a port of that path: csCam / csProj, csBackOrder, csDrawLayer (sheets, cells, keys,
// repeat / gapX, scroll, bob, spin, tint, additive, relief from normals with the stage lights, thickness, tilt, haze),
// csDrawFloor / csHazeFloor, csDrawModel (csModelVerts / csPoseMat / csParents / csModelWorld / poses / csModelTex)
// drawn as the editor's WebGL path draws (csDrawModelGpu: one shared depth buffer, solid models write it, texel
// sampling, near clipping, perspective-correct colours). The moment drawn: the stage's thumbCam.t (ms), else 0, with
// every trigger in its start state (no effects: csFxNow with nothing fired).
// Portable: no Windows API (files: _wfopen_s on Windows, fopen on rebuild::SysPath elsewhere). Header-only.
// Shared by installer.cpp and installer_linux.cpp (after rebuild.h).
#pragma once
#include "rebuild.h"
#include "pngread.h"
#include <array>
#include <cmath>
#include <ctime>
#include <map>
#include <memory>

namespace thumbrender {
namespace detail {
using rebuild::Bytes;

// ---------------------------------------------------------------- files
inline std::wstring Widen(const std::string& s) {   // UTF-8 -> wide (UTF-16 or UTF-32, as wchar_t is)
    std::wstring w;
    for (size_t i = 0; i < s.size();) {
        const uint8_t c = uint8_t(s[i]);
        const int k = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 0;
        uint32_t v = k == 0 ? c : k == 1 ? c & 0x1F : k == 2 ? c & 0x0F : c & 0x07;
        size_t j = 1;
        for (; j <= size_t(k) && i + j < s.size(); j++) v = v << 6 | (uint8_t(s[i + j]) & 0x3F);
        i += j;
        if (sizeof(wchar_t) == 2 && v >= 0x10000) { v -= 0x10000; w += wchar_t(0xD800 + (v >> 10)); w += wchar_t(0xDC00 + (v & 0x3FF)); }
        else w += wchar_t(v);
    }
    return w;
}
inline bool ReadAll(const std::wstring& path, Bytes& out) {
    out.clear();
    FILE* f = nullptr;
#if defined(_MSC_VER)
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0) f = nullptr;
#elif MVC2_WIN
    f = _wfopen(path.c_str(), L"rb");
#else
    f = fopen(rebuild::SysPath(path).c_str(), "rb");
#endif
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    const long long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || sz > (1ll << 30)) { fclose(f); return false; }
    out.resize(size_t(sz));
    const bool ok = out.empty() || fread(out.data(), 1, out.size(), f) == out.size();
    fclose(f);
    return ok;
}

// ---------------------------------------------------------------- JSON (enough for stage.json)
struct J {
    enum Type { Null, Bool, Num, Str, Arr, Obj } t = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<J> a;
    std::vector<std::pair<std::string, J>> o;
    const J* Get(const char* k) const {
        if (t != Obj) return nullptr;
        for (const auto& p : o) if (p.first == k) return &p.second;
        return nullptr;
    }
};
struct JParse {
    const char* p;
    const char* e;
    void Ws() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++; }
    static void Put(std::string& s, uint32_t v) {
        if (v < 0x80) s += char(v);
        else if (v < 0x800) { s += char(0xC0 | v >> 6); s += char(0x80 | (v & 0x3F)); }
        else if (v < 0x10000) { s += char(0xE0 | v >> 12); s += char(0x80 | (v >> 6 & 0x3F)); s += char(0x80 | (v & 0x3F)); }
        else { s += char(0xF0 | v >> 18); s += char(0x80 | (v >> 12 & 0x3F)); s += char(0x80 | (v >> 6 & 0x3F)); s += char(0x80 | (v & 0x3F)); }
    }
    bool Hex4(uint32_t& v) {
        if (e - p < 4) return false;
        v = 0;
        for (int i = 0; i < 4; i++) {
            const char c = *p++;
            v <<= 4;
            if (c >= '0' && c <= '9') v |= uint32_t(c - '0');
            else if (c >= 'a' && c <= 'f') v |= uint32_t(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= uint32_t(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool String(std::string& s) {
        if (p >= e || *p != '"') return false;
        p++;
        while (p < e && *p != '"') {
            if (*p != '\\') { s += *p++; continue; }
            if (++p >= e) return false;
            const char c = *p++;
            switch (c) {
                case 'n': s += '\n'; break;
                case 't': s += '\t'; break;
                case 'r': s += '\r'; break;
                case 'b': s += '\b'; break;
                case 'f': s += '\f'; break;
                case 'u': {
                    uint32_t v;
                    if (!Hex4(v)) return false;
                    if (v >= 0xD800 && v < 0xDC00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                        p += 2;
                        uint32_t lo;
                        if (!Hex4(lo)) return false;
                        v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    Put(s, v);
                    break;
                }
                default: s += c; break;
            }
        }
        if (p >= e) return false;
        p++;
        return true;
    }
    bool Value(J& v, int depth) {
        if (depth > 64) return false;
        Ws();
        if (p >= e) return false;
        const char c = *p;
        if (c == '{') {
            v.t = J::Obj;
            p++;
            Ws();
            if (p < e && *p == '}') { p++; return true; }
            for (;;) {
                Ws();
                std::string k;
                if (!String(k)) return false;
                Ws();
                if (p >= e || *p != ':') return false;
                p++;
                v.o.emplace_back(std::move(k), J());
                if (!Value(v.o.back().second, depth + 1)) return false;
                Ws();
                if (p < e && *p == ',') { p++; continue; }
                if (p < e && *p == '}') { p++; return true; }
                return false;
            }
        }
        if (c == '[') {
            v.t = J::Arr;
            p++;
            Ws();
            if (p < e && *p == ']') { p++; return true; }
            for (;;) {
                v.a.emplace_back();
                if (!Value(v.a.back(), depth + 1)) return false;
                Ws();
                if (p < e && *p == ',') { p++; continue; }
                if (p < e && *p == ']') { p++; return true; }
                return false;
            }
        }
        if (c == '"') { v.t = J::Str; return String(v.s); }
        if (e - p >= 4 && !memcmp(p, "true", 4)) { v.t = J::Bool; v.b = true; p += 4; return true; }
        if (e - p >= 5 && !memcmp(p, "false", 5)) { v.t = J::Bool; v.b = false; p += 5; return true; }
        if (e - p >= 4 && !memcmp(p, "null", 4)) { v.t = J::Null; p += 4; return true; }
        // a number
        std::string num;
        while (p < e && (isdigit(uint8_t(*p)) || *p == '-' || *p == '+' || *p == '.' || *p == 'e' || *p == 'E')) num += *p++;
        if (num.empty()) return false;
        v.t = J::Num;
        v.n = strtod(num.c_str(), nullptr);
        return true;
    }
};
inline bool ParseJson(const Bytes& b, J& out) {
    JParse jp{reinterpret_cast<const char*>(b.data()), reinterpret_cast<const char*>(b.data()) + b.size()};
    if (b.size() >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) jp.p += 3;
    return jp.Value(out, 0);
}
// JavaScript's ways of reading a value: `v || d`, `v ?? d`, truthiness
inline double JNum(const J* v, double d) {   // the value as a number (NaN for what isn't one)
    if (!v) return d;
    switch (v->t) {
        case J::Num: return v->n;
        case J::Bool: return v->b ? 1 : 0;
        case J::Str: { if (v->s.empty()) return 0; char* end = nullptr; const double x = strtod(v->s.c_str(), &end); return end && *end == 0 ? x : NAN; }
        case J::Null: return 0;
        default: return NAN;
    }
}
inline bool Truthy(const J* v) {
    if (!v) return false;
    switch (v->t) {
        case J::Null: return false;
        case J::Bool: return v->b;
        case J::Num: return v->n != 0 && !std::isnan(v->n);
        case J::Str: return !v->s.empty();
        default: return true;
    }
}
inline double Or(const J* v, double d) { return Truthy(v) ? JNum(v, d) : d; }                  // v || d
inline double Qq(const J* v, double d) { return (!v || v->t == J::Null) ? d : JNum(v, d); }    // v ?? d
inline bool IsFalse(const J* v) { return v && v->t == J::Bool && !v->b; }                       // v === false
inline std::string Str(const J* v) { return v && v->t == J::Str ? v->s : std::string(); }

// "#rrggbb" (or "#rgb") -> 0..255
inline void Hex(const std::string& s, double out[3], const double def[3]) {
    for (int i = 0; i < 3; i++) out[i] = def[i];
    if (s.size() < 2 || s[0] != '#') return;
    std::string h = s.substr(1);
    if (h.size() == 3) h = std::string{h[0], h[0], h[1], h[1], h[2], h[2]};
    char* end = nullptr;
    const long n = strtol(h.substr(0, 6).c_str(), &end, 16);   // (as parseInt(s.slice(1), 16): what parses)
    out[0] = double((n >> 16) & 255); out[1] = double((n >> 8) & 255); out[2] = double(n & 255);
}
inline void HexW(const std::string& s, double out[3]) { static const double w[3] = {255, 255, 255}; Hex(s.empty() ? std::string("#ffffff") : s, out, w); }

// ---------------------------------------------------------------- the stage
constexpr double kCamDist = 812, kBack = 250, kFront = 60, kUpt = 2.2, kPi = 3.14159265358979323846;
constexpr int kW = 512, kH = 384;
constexpr double kDefaultT = 800;   // ms (see RenderStage)   // the editor's canvas (512 x round(288 / 0.75))
inline double LayerZ(double d) { return d < 0 ? d * kBack : d * kFront; }
inline double JsMod(double a, double b) { return std::fmod(a, b); }   // (JS %: the sign of a)

struct Key {
    double t = 0;
    bool has[7] = {};
    double v[7] = {};
    std::string ease;
};
enum { KX, KY, KZ, KYAW, KPITCH, KROLL, KSCALE };
static const char* const kKeyNames[7] = {"x", "y", "z", "yaw", "pitch", "roll", "scale"};

struct Layer {
    const J* j = nullptr;
    int idx = 0;
    std::string name, image, model, normalMap, heightMap, tint, parent, id, clock, zoomDark;
    bool isModel = false, visible = true, opacityHas = false, additive = false, behind = false, floor = false, overFloor = false,
         underFloor = false, floorCut = false, platform = false, repeat = true, repeatY = false, normals = false, noHaze = false,
         once = false, worldPose = false, twoSided = false, depthTest = true, poseBlend = false, extrudeSmooth = false, zoomGrowZ = false;
    double depth = NAN, opacity = 1, x = 0, y = 0, scaleOr = 1, scaleQq = 1, sxOr = 1, syOr = 1, gapX = 0, scrollX = 0, scrollY = 0,
           bob = 0, bobT = 4, bobPhase = 0, bobFrom = 0, angle = 0, spin = 0, spinX = 0, spinZ = 0, tilt = 0, extrude = 0, extrudeShade = 0.55,
           normalStr = 1, normalLights = 0, loop = 0, frames = 1, cols = 0, cells = 0, frameW = 0, frameH = 0, repeatShiftX = 0, repeatShiftY = 0,
           dropRate = 1, bright = 1, z = 0, yaw = 0, pitch = 0, roll = 0, light = 0.5, wave = 0, waveT = 6, waveStep = 30, uvScrollU = 0,
           uvScrollV = 0, pulse = 0, pulseT = 1, pulsePhase = 0, pulsePow = 1, zoomGrow = 0, zoomGrowX = 0, zoomGrowY = 0, zoomGrowAtZ = 0,
           zoomGrowWide = 1, zoomDarkFrom = 0, zoomDarkTo = 0, scaleX = 1, scaleY = 1, scaleZ = 1, bump = 1;
    std::vector<double> ms, order, poseMs;
    std::vector<std::vector<double>> boxes;
    std::vector<Key> keys;
    std::vector<std::string> poses;
    std::vector<const J*> anims;   // "anims": its other animations ({name, keys, loop, once}; a trigger's "anim" picks one)
    double tOver = NAN;            // a trigger restarted its animation long ago (thumb_floor<n>.png): its time, ms
};

inline void ReadNums(const J* v, std::vector<double>& out) {
    out.clear();
    if (v && v->t == J::Arr) for (const J& q : v->a) out.push_back(JNum(&q, 0));
}
inline void ReadKeys(const J* ks, std::vector<Key>& out) {
    out.clear();
    if (ks && ks->t == J::Arr) for (const J& q : ks->a) {
        Key k;
        k.t = JNum(q.Get("t"), 0);
        if (std::isnan(k.t)) k.t = 0;
        for (int i = 0; i < 7; i++) { const J* v = q.Get(kKeyNames[i]); if (v) { k.has[i] = true; k.v[i] = JNum(v, 0); } }
        k.ease = Str(q.Get("ease"));
        out.push_back(k);
    }
}
inline Layer ParseLayer(const J& j, int idx) {
    Layer L;
    L.j = &j; L.idx = idx;
    auto g = [&](const char* k) { return j.Get(k); };
    L.name = Str(g("name")); L.image = Str(g("image")); L.model = Str(g("model")); L.normalMap = Str(g("normalMap")); L.heightMap = Str(g("heightMap"));
    L.tint = Str(g("tint")); L.parent = Str(g("parent")); L.id = Str(g("id")); L.clock = Str(g("clock")); L.zoomDark = Str(g("zoomDark"));
    L.isModel = Truthy(g("model"));
    L.visible = !IsFalse(g("visible"));
    { const J* o = g("opacity"); L.opacityHas = o != nullptr; L.opacity = o ? JNum(o, 1) : 1; }
    L.additive = Truthy(g("additive")); L.behind = Truthy(g("behind")); L.floor = Truthy(g("floor")); L.overFloor = Truthy(g("overFloor"));
    L.underFloor = Truthy(g("underFloor")); L.floorCut = Truthy(g("floorCut")); L.platform = Truthy(g("platform"));
    L.repeat = !IsFalse(g("repeat")); L.repeatY = Truthy(g("repeatY")); L.normals = Truthy(g("normals")); L.noHaze = Truthy(g("noHaze"));
    L.once = Truthy(g("once")); L.worldPose = Truthy(g("worldPose")); L.twoSided = Truthy(g("twoSided")); L.depthTest = !IsFalse(g("depthTest"));
    L.poseBlend = Truthy(g("poseBlend")); L.extrudeSmooth = Truthy(g("extrudeSmooth")); L.zoomGrowZ = Truthy(g("zoomGrowZ"));
    { const J* d = g("depth"); L.depth = d && d->t != J::Null ? JNum(d, NAN) : NAN; }
    L.x = Or(g("x"), 0); L.y = Or(g("y"), 0); L.scaleOr = Or(g("scale"), 1); L.scaleQq = Qq(g("scale"), 1);
    L.sxOr = Or(g("sx"), 1); L.syOr = Or(g("sy"), 1); L.gapX = Or(g("gapX"), 0); L.scrollX = Or(g("scrollX"), 0); L.scrollY = Or(g("scrollY"), 0);
    L.bob = Or(g("bob"), 0); L.bobT = Or(g("bobT"), 4); L.bobPhase = Or(g("bobPhase"), 0); L.bobFrom = Or(g("bobFrom"), 0);
    L.angle = Or(g("angle"), 0); L.spin = Or(g("spin"), 0); L.spinX = Or(g("spinX"), 0); L.spinZ = Or(g("spinZ"), 0);
    L.tilt = Or(g("tilt"), 0); L.extrude = Or(g("extrude"), 0);
    { const J* v = g("extrudeShade"); L.extrudeShade = v ? JNum(v, 0.55) : 0.55; }
    { const J* v = g("normalStr"); L.normalStr = v ? JNum(v, 1) : 1; }
    L.normalLights = Or(g("normalLights"), 0); L.loop = Or(g("loop"), 0);
    L.frames = Or(g("frames"), 1); L.cols = Or(g("cols"), 0); L.cells = Or(g("cells"), 0); L.frameW = JNum(g("frameW"), 0); L.frameH = JNum(g("frameH"), 0);
    L.repeatShiftX = Or(g("repeatShiftX"), 0); L.repeatShiftY = Or(g("repeatShiftY"), 0); L.dropRate = Qq(g("dropRate"), 1);
    { const J* v = g("bright"); L.bright = v ? JNum(v, 1) : 1; }
    L.z = Or(g("z"), 0); L.yaw = Or(g("yaw"), 0); L.pitch = Or(g("pitch"), 0); L.roll = Or(g("roll"), 0);
    L.light = Qq(g("light"), 0.5);
    L.wave = Or(g("wave"), 0); L.waveT = Or(g("waveT"), 6); L.waveStep = Qq(g("waveStep"), 30);
    L.uvScrollU = Or(g("uvScrollU"), 0); L.uvScrollV = Or(g("uvScrollV"), 0);
    L.pulse = JNum(g("pulse"), 0); L.pulseT = Or(g("pulseT"), 1); L.pulsePhase = Or(g("pulsePhase"), 0); L.pulsePow = Or(g("pulsePow"), 1);
    L.zoomGrow = Or(g("zoomGrow"), 0); L.zoomGrowX = Or(g("zoomGrowX"), 0); L.zoomGrowY = Or(g("zoomGrowY"), 0); L.zoomGrowAtZ = Or(g("zoomGrowAtZ"), 0);
    L.zoomGrowWide = Qq(g("zoomGrowWide"), 1); L.zoomDarkFrom = Or(g("zoomDarkFrom"), 0); L.zoomDarkTo = Or(g("zoomDarkTo"), 0);
    auto stretch = [&](const char* k) { const double v = Qq(g(k), 1), q = (v != 0 && !std::isnan(v)) ? v : 1; return (std::max)(0.001, (std::min)(1000.0, q)); };
    L.scaleX = stretch("scaleX"); L.scaleY = stretch("scaleY"); L.scaleZ = stretch("scaleZ");
    L.bump = Qq(g("bump"), 1);
    ReadNums(g("ms"), L.ms);
    ReadNums(g("order"), L.order);
    { const J* v = g("poseMs"); if (v && v->t == J::Arr) ReadNums(v, L.poseMs); else if (JNum(v, 0) > 0) L.poseMs.push_back(JNum(v, 0)); }
    if (const J* b = g("boxes")) if (b->t == J::Arr) for (const J& q : b->a) { std::vector<double> r; ReadNums(&q, r); while (r.size() < 6) r.push_back(0); L.boxes.push_back(r); }
    ReadKeys(g("keys"), L.keys);
    if (const J* an = g("anims")) if (an->t == J::Arr) for (const J& q : an->a) if (q.t == J::Obj) L.anims.push_back(&q);
    if (const J* ps = g("poses")) if (ps->t == J::Arr) for (const J& q : ps->a) if (q.t == J::Str) L.poses.push_back(q.s);
    return L;
}

struct Light {
    std::string type, anim, anchor;
    bool off = false;
    double col[3] = {255, 255, 255}, intensity = 1, x = 0, y = 0, depth = 0, radius = 0, speed = 1, phase = 0, swing = 0, ax = 0, ay = 0;
};
struct Haze { bool on = false; double amount = 0, from = -2, to = -30; std::string color; };
struct Cam { double p00, p11, m9, y, x, zoom; };

// ---------------------------------------------------------------- pictures and models
struct Pic {
    int w = 0, h = 0;
    std::vector<uint8_t> px;                 // RGBA, straight alpha
    bool slopesTried = false, slopesOk = false;
    std::vector<uint8_t> slope[4];           // csSlopes: alpha masks facing right / left / up / down
};
struct MVert { double p[3], n[3], uv[2], c[3]; int vi; };
struct Model { std::vector<MVert> v; };

// csParseObj (null: a face pointing at a missing position, or nothing at all)
inline std::unique_ptr<Model> ParseObj(const Bytes& b) {
    std::vector<std::array<double, 3>> P, C, N;
    std::vector<std::array<double, 2>> T;
    auto m = std::make_unique<Model>();
    const char* s = reinterpret_cast<const char*>(b.data());
    const char* e = s + b.size();
    std::vector<std::string> tok;
    auto num = [](const std::string& t) -> double {   // +t || 0 (JS: the whole token is a number, else 0)
        if (t.empty()) return 0;
        char* end = nullptr;
        const double v = strtod(t.c_str(), &end);
        return (end && *end == 0 && !std::isnan(v)) ? v : 0;
    };
    while (s < e) {
        const char* le = s;
        while (le < e && *le != '\n') le++;
        tok.clear();
        for (const char* q = s; q < le;) {
            while (q < le && (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\v' || *q == '\f')) q++;
            const char* st = q;
            while (q < le && !(*q == ' ' || *q == '\t' || *q == '\r' || *q == '\v' || *q == '\f')) q++;
            if (q > st) tok.emplace_back(st, size_t(q - st));
        }
        s = le + 1;
        if (tok.empty() || tok[0][0] == '#') continue;
        const std::string& k = tok[0];
        auto at = [&](size_t i) { return i < tok.size() ? num(tok[i]) : 0.0; };
        if (k == "v") {
            P.push_back({at(1), at(2), at(3)});
            if (tok.size() >= 7) C.push_back({(std::max)(0.0, (std::min)(1.0, at(4))), (std::max)(0.0, (std::min)(1.0, at(5))), (std::max)(0.0, (std::min)(1.0, at(6)))});
            else C.push_back({1, 1, 1});
        } else if (k == "vt") T.push_back({at(1), at(2)});
        else if (k == "vn") N.push_back({at(1), at(2), at(3)});
        else if (k == "f") {
            auto ix = [](const std::string& w, size_t n) -> long {
                if (w.empty()) return -1;
                char* end = nullptr;
                long i = strtol(w.c_str(), &end, 10);
                if (end == w.c_str()) return -1;
                i = i < 0 ? long(n) + i : i - 1;
                return i >= 0 && size_t(i) < n ? i : -1;
            };
            std::vector<std::array<long, 3>> c;
            for (size_t i = 1; i < tok.size() && i < 65; i++) {
                std::string parts[3];
                int pi = 0;
                for (char ch : tok[i]) { if (ch == '/') { if (pi < 2) pi++; else break; } else parts[pi] += ch; }
                c.push_back({ix(parts[0], P.size()), ix(parts[1], T.size()), ix(parts[2], N.size())});
            }
            for (const auto& r : c) if (r[0] < 0) return nullptr;
            for (size_t t = 1; t + 1 < c.size() && m->v.size() / 3 < 60000; t++) {
                const std::array<long, 3> tri[3] = {c[0], c[t], c[t + 1]};
                const auto &A = P[size_t(tri[0][0])], &B = P[size_t(tri[1][0])], &D = P[size_t(tri[2][0])];
                const double e1[3] = {B[0] - A[0], B[1] - A[1], B[2] - A[2]}, e2[3] = {D[0] - A[0], D[1] - A[1], D[2] - A[2]};
                double fn[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
                const double fl = std::sqrt(fn[0] * fn[0] + fn[1] * fn[1] + fn[2] * fn[2]);
                if (fl > 1e-12) { fn[0] /= fl; fn[1] /= fl; fn[2] /= fl; } else { fn[0] = 0; fn[1] = 0; fn[2] = 1; }
                for (const auto& r : tri) {
                    MVert q;
                    const auto& p = P[size_t(r[0])];
                    q.p[0] = p[0]; q.p[1] = p[1]; q.p[2] = p[2];
                    if (r[2] >= 0) { const auto& n = N[size_t(r[2])]; q.n[0] = n[0]; q.n[1] = n[1]; q.n[2] = n[2]; }
                    else { q.n[0] = fn[0]; q.n[1] = fn[1]; q.n[2] = fn[2]; }
                    if (r[1] >= 0) { q.uv[0] = T[size_t(r[1])][0]; q.uv[1] = 1 - T[size_t(r[1])][1]; } else { q.uv[0] = 0.5; q.uv[1] = 0.5; }
                    const auto& cc = C[size_t(r[0])];
                    q.c[0] = cc[0]; q.c[1] = cc[1]; q.c[2] = cc[2];
                    q.vi = int(r[0]);
                    m->v.push_back(q);
                }
            }
        }
    }
    if (m->v.empty()) return nullptr;
    return m;
}

// ---------------------------------------------------------------- the canvas
struct Canvas {
    int W = kW, H = kH;
    std::vector<float> c;   // RGB 0..255 (always opaque: the background fills it first)
    int cx0 = 0, cy0 = 0, cx1 = kW, cy1 = kH;   // the clip rectangle
};
// A picture as drawn: its colours x k (k 0..1), or (flat) one colour k (0..255) in its shape; mask = an alpha-only
// picture (the relief's slope pictures). tintMix: csTinted's multiply (see-through pixels lean to the tint colour).
struct Paint {
    const uint8_t* rgba = nullptr;
    const uint8_t* mask = nullptr;
    int w = 0, h = 0;
    bool flat = false, tintMix = false;
    double k[3] = {1, 1, 1};
};
// drawImage(pic, sx, sy, sw, sh, dx, dy, dw, dh) under setTransform(a, b, c, d, e, f), nearest texel (the editor draws
// with imageSmoothingEnabled = false), globalAlpha ga, "lighter" (added) or source-over.
inline void DrawImage(Canvas& cv, const Paint& pic, double sx, double sy, double sw, double sh, const double M[6], double dx, double dy, double dw, double dh, double ga, bool lighter) {
    if (ga <= 0 || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0 || pic.w <= 0 || pic.h <= 0) return;
    const double a = M[0], b = M[1], c = M[2], d = M[3], e = M[4], f = M[5], det = a * d - b * c;
    if (!(std::fabs(det) > 1e-12) || !std::isfinite(det)) return;
    double xs[4], ys[4];
    const double cxs[4] = {dx, dx + dw, dx, dx + dw}, cys[4] = {dy, dy, dy + dh, dy + dh};
    for (int i = 0; i < 4; i++) { xs[i] = a * cxs[i] + c * cys[i] + e; ys[i] = b * cxs[i] + d * cys[i] + f; }
    double bx0 = xs[0], bx1 = xs[0], by0 = ys[0], by1 = ys[0];
    for (int i = 1; i < 4; i++) { bx0 = (std::min)(bx0, xs[i]); bx1 = (std::max)(bx1, xs[i]); by0 = (std::min)(by0, ys[i]); by1 = (std::max)(by1, ys[i]); }
    if (!(bx1 > cv.cx0) || !(bx0 < cv.cx1) || !(by1 > cv.cy0) || !(by0 < cv.cy1)) return;
    const int px0 = (std::max)(cv.cx0, int(std::floor(bx0))), px1 = (std::min)(cv.cx1 - 1, int(std::ceil(bx1)));
    const int py0 = (std::max)(cv.cy0, int(std::floor(by0))), py1 = (std::min)(cv.cy1 - 1, int(std::ceil(by1)));
    const double ia = d / det, ic = -c / det, ib = -b / det, id = a / det;
    const double us = sw / dw, vs = sh / dh;
    const int u0 = (std::max)(0, int(std::floor(sx))), u1 = (std::min)(pic.w, int(std::ceil(sx + sw))) - 1;
    const int v0 = (std::max)(0, int(std::floor(sy))), v1 = (std::min)(pic.h, int(std::ceil(sy + sh))) - 1;
    if (u1 < u0 || v1 < v0) return;
    const float gaf = float(ga);
    for (int py = py0; py <= py1; py++) {
        const double Y = py + 0.5 - f;
        double lx = ia * (px0 + 0.5 - e) + ic * Y, ly = ib * (px0 + 0.5 - e) + id * Y;
        float* o = &cv.c[(size_t(py) * size_t(cv.W) + size_t(px0)) * 3];
        for (int px = px0; px <= px1; px++, lx += ia, ly += ib, o += 3) {
            if (lx < dx || lx >= dx + dw || ly < dy || ly >= dy + dh) continue;
            int iu = int(std::floor(sx + (lx - dx) * us)), iv = int(std::floor(sy + (ly - dy) * vs));
            iu = iu < u0 ? u0 : iu > u1 ? u1 : iu;
            iv = iv < v0 ? v0 : iv > v1 ? v1 : iv;
            const size_t ti = size_t(iv) * size_t(pic.w) + size_t(iu);
            const int al = pic.mask ? pic.mask[ti] : pic.rgba[ti * 4 + 3];
            if (!al) continue;
            const float A = gaf * float(al) / 255.f;
            float r, g, bl;
            if (pic.flat) { r = float(pic.k[0]); g = float(pic.k[1]); bl = float(pic.k[2]); }
            else if (pic.tintMix) {
                const float fa = float(al) / 255.f;
                r = float(pic.k[0]) * (255.f * (1 - fa) + pic.rgba[ti * 4] * fa);
                g = float(pic.k[1]) * (255.f * (1 - fa) + pic.rgba[ti * 4 + 1] * fa);
                bl = float(pic.k[2]) * (255.f * (1 - fa) + pic.rgba[ti * 4 + 2] * fa);
            } else { r = float(pic.k[0]) * pic.rgba[ti * 4]; g = float(pic.k[1]) * pic.rgba[ti * 4 + 1]; bl = float(pic.k[2]) * pic.rgba[ti * 4 + 2]; }
            if (lighter) { o[0] = (std::min)(255.f, o[0] + r * A); o[1] = (std::min)(255.f, o[1] + g * A); o[2] = (std::min)(255.f, o[2] + bl * A); }
            else { o[0] += (r - o[0]) * A; o[1] += (g - o[1]) * A; o[2] += (bl - o[2]) * A; }
        }
    }
}
inline void FillRect(Canvas& cv, double x, double y, double w, double h, const double col[3], double ga) {
    const int x0 = (std::max)(cv.cx0, int(std::lround(x))), x1 = (std::min)(cv.cx1, int(std::lround(x + w)));
    const int y0 = (std::max)(cv.cy0, int(std::lround(y))), y1 = (std::min)(cv.cy1, int(std::lround(y + h)));
    const float A = float((std::max)(0.0, (std::min)(1.0, ga)));
    for (int py = y0; py < y1; py++)
        for (int px = x0; px < x1; px++) {
            float* o = &cv.c[(size_t(py) * size_t(cv.W) + size_t(px)) * 3];
            for (int k = 0; k < 3; k++) o[k] += (float(col[k]) - o[k]) * A;
        }
}

// ---------------------------------------------------------------- the renderer
struct Stage {
    std::wstring dir;
    J root;
    std::vector<Layer> layers;
    std::vector<Light> lights;
    Haze haze;
    std::string bg = "#ffffff";
    std::string floorStyle = "perspective", floorColor = "#d9d9d9", floorImage;
    double floorFar = 0, floorTile = 384;
    bool floorFarHas = false;
    bool hasThumbCam = false, tcClash = true, tcTHas = false, tcCamHas = false;
    double tcX = 0, tcT = 0;
    const J* tcCam = nullptr;
    double maxWidth = 0, stageWidth = 0, stageCenter = 0;
    bool platAlways = false;   // "platformsAlways": every picture shows its platforms (2026-12-27)
    bool fbOn = false, fbRepeatYPerFloor = false, fbMoveModels = false;
    double fbDrop = 3379.2;
    int fbBreaks = 3;
    bool cycle = false;   // a Danger Room (playlist) stage: no floor pictures
    double fbPrev = 0;    // the floor drawn (cs.fbPrev: 0 = the top, thumb.png; thumb_floor<n>.png = n - 1; 2026-12-21)
    std::map<std::string, std::unique_ptr<Pic>> pics;        // file -> picture (null: missing / unreadable)
    std::map<std::string, std::unique_ptr<Model>> models;    // file -> model (null: missing / unreadable)
    std::map<int, std::unique_ptr<Pic>> baked;               // layer index -> its texture with the normal map baked in
};

inline Pic* GetPic(Stage& st, const std::string& file) {
    if (file.empty()) return nullptr;
    auto it = st.pics.find(file);
    if (it != st.pics.end()) return it->second.get();
    std::unique_ptr<Pic> p;
    Bytes b;
    if (ReadAll(st.dir + L"\\" + Widen(file), b)) {
        pngread::Image im;
        std::string why;
        if (pngread::Decode(b.data(), b.size(), im, why)) { p = std::make_unique<Pic>(); p->w = im.w; p->h = im.h; p->px = std::move(im.px); }
    }
    Pic* r = p.get();
    st.pics[file] = std::move(p);
    return r;
}
inline Model* GetModel(Stage& st, const std::string& file) {
    if (file.empty()) return nullptr;
    auto it = st.models.find(file);
    if (it != st.models.end()) return it->second.get();
    std::unique_ptr<Model> m;
    Bytes b;
    if (ReadAll(st.dir + L"\\" + Widen(file), b)) m = ParseObj(b);
    Model* r = m.get();
    st.models[file] = std::move(m);
    return r;
}

inline bool LoadStage(const std::wstring& dir, Stage& st, std::string& why) {
    st.dir = dir;
    Bytes b;
    if (!ReadAll(dir + L"\\stage.json", b)) { why = "no stage.json"; return false; }
    if (!ParseJson(b, st.root) || st.root.t != J::Obj) { why = "stage.json doesn't parse"; return false; }
    const J& r = st.root;
    if (const J* ls = r.Get("layers")) if (ls->t == J::Arr) for (size_t i = 0; i < ls->a.size(); i++) if (ls->a[i].t == J::Obj) st.layers.push_back(ParseLayer(ls->a[i], int(st.layers.size())));
    { const std::string bg = Str(r.Get("bg")); if (!bg.empty()) st.bg = bg; }
    if (const J* f = r.Get("floor")) if (f->t == J::Obj) {
        if (const J* v = f->Get("style")) if (v->t == J::Str) st.floorStyle = v->s;
        if (const J* v = f->Get("color")) if (v->t == J::Str) st.floorColor = v->s;
        if (const J* v = f->Get("image")) if (v->t == J::Str) st.floorImage = v->s;
        if (const J* v = f->Get("tile")) st.floorTile = JNum(v, 384);
        if (const J* v = f->Get("far")) if (v->t == J::Num) { st.floorFarHas = true; st.floorFar = v->n; }
    }
    if (const J* ls = r.Get("lights")) if (ls->t == J::Arr) for (const J& l : ls->a) {
        if (l.t != J::Obj) continue;
        Light q;
        q.type = Str(l.Get("type")); q.anim = Str(l.Get("anim")); q.anchor = Str(l.Get("anchor"));
        q.off = Truthy(l.Get("off"));
        HexW(Str(l.Get("color")), q.col);
        q.intensity = Qq(l.Get("intensity"), 1);
        q.x = Or(l.Get("x"), 0); q.y = Or(l.Get("y"), 0); q.depth = Or(l.Get("depth"), 0);
        q.radius = Or(l.Get("radius"), 0); q.speed = Qq(l.Get("speed"), 1); q.phase = Or(l.Get("phase"), 0); q.swing = Or(l.Get("swing"), 0);
        q.ax = Or(l.Get("ax"), 0); q.ay = Or(l.Get("ay"), 0);
        st.lights.push_back(q);
    }
    if (const J* h = r.Get("haze")) if (h->t == J::Obj) {
        st.haze.on = true;
        st.haze.amount = JNum(h->Get("amount"), 0);
        st.haze.from = Qq(h->Get("from"), -2);
        st.haze.to = Qq(h->Get("to"), -30);
        st.haze.color = Str(h->Get("color"));
    }
    if (const J* tc = r.Get("thumbCam")) if (Truthy(tc)) {
        st.hasThumbCam = true;
        st.tcClash = Str(tc->Get("view")) == "clash";
        st.tcX = Or(tc->Get("x"), 0);
        if (const J* t = tc->Get("t")) if (t->t != J::Null) { st.tcTHas = true; st.tcT = JNum(t, 0); }
        if (const J* c = tc->Get("cam")) if (c->t == J::Obj && JNum(c->Get("p00"), 0) > 0 && JNum(c->Get("p11"), 0) > 0) { st.tcCamHas = true; st.tcCam = c; }
    }
    st.maxWidth = JNum(r.Get("maxWidth"), 0);
    { const J* pa = r.Get("platformsAlways"); st.platAlways = pa && pa->t == J::Bool && pa->b; }
    st.stageWidth = JNum(r.Get("stageWidth"), 0);
    st.stageCenter = Or(r.Get("stageCenter"), 0);
    if (const J* fb = r.Get("floorBreak")) if (Truthy(fb) && fb->t == J::Obj) {
        st.fbOn = true;
        st.fbRepeatYPerFloor = Truthy(fb->Get("repeatYPerFloor"));
        st.fbDrop = Qq(fb->Get("drop"), 3379.2);
        st.fbMoveModels = Truthy(fb->Get("moveModels"));
        const J* br = fb->Get("breaks");
        if (!br || br->t == J::Null) br = fb->Get("floors");
        const double nb = std::round(Qq(br, 3));
        st.fbBreaks = (std::max)(1, (std::min)(10, std::isnan(nb) || nb == 0 ? 3 : int(nb)));   // (as csFloorThumbs: breaks ?? floors ?? 3)
    }
    st.cycle = Truthy(r.Get("cycle"));
    for (auto& v : {&st.maxWidth, &st.stageWidth, &st.stageCenter}) if (std::isnan(*v)) *v = 0;
    return true;
}

struct Frame {
    Stage& st;
    Canvas cv;
    Cam cam{};
    double t = 0;                 // csNow(), ms
    double zoomForGrow = 1;       // csCam().zoom as csModelVerts reads it
    std::vector<float> zbuf;      // the frame's shared model depth (csFrameZ / the GPU depth buffer)
    std::vector<float> mbuf;      // one model's picture (premultiplied RGBA 0..1), as the GPU's hidden canvas
    struct RL { bool key; double x, y, z, rad, r, g, b; };
    std::vector<RL> relief;       // csReliefLights
    bool reliefMade = false;
    explicit Frame(Stage& s) : st(s) {}
    void Proj(double x, double y, double z, double& sx, double& sy) const {
        const double vx = x - cam.x, vy = y - cam.y, vz = z - kCamDist, w = -vz;
        sx = (vx * cam.p00 / w + 1) / 2 * cv.W;
        sy = (1 - (vy * cam.p11 + vz * cam.m9) / w) / 2 * cv.H;
    }
    // ---- haze (csHazeF)
    double HazeF(double z) const {
        const Haze& h = st.haze;
        if (!h.on || !(h.amount > 0)) return 0;
        const double from = (std::min)(0.0, h.from), to = (std::min)(from - 0.5, h.to), z0 = LayerZ(from), z1 = LayerZ(to);
        if (z >= z0) return 0;
        const double tt = (std::min)(1.0, (z0 - z) / (std::max)(1.0, z0 - z1));
        return (std::min)(1.0, h.amount) * (1 - (1 - tt) * (1 - tt));
    }
    void HazeCol(double out[3]) const { static const double d[3] = {200, 180, 200}; Hex(st.haze.color.empty() ? std::string("#c8b4c8") : st.haze.color, out, d); }

    // ---- sheets / frames (csSheet, csCell, csCellRect, csFrameAt)
    struct Sheet { int n, nc, cols, rows; double fw, fh; bool boxed; };
    static Sheet SheetOf(const Layer& L, const Pic& img) {
        const bool ord = !L.order.empty();
        const int n = ord ? int(L.order.size()) : (std::max)(1, int(L.frames)), nc = ord ? (std::max)(1, L.cells > 0 ? int(L.cells) : n) : n;
        const int cols = (std::max)(1, (std::min)(nc, L.cols > 0 ? int(L.cols) : nc)), rows = (nc + cols - 1) / cols;
        if (ord && int(L.boxes.size()) == nc && L.frameW > 0 && L.frameH > 0) return {n, nc, cols, rows, L.frameW, L.frameH, true};
        return {n, nc, cols, rows, double(img.w) / cols, double(img.h) / rows, false};
    }
    static double Ms(const Layer& L, int i) { return L.ms.empty() ? 100 : L.ms[size_t((std::min)(i, int(L.ms.size()) - 1))]; }
    static int FrameAt(const Layer& L, int n, double t) {
        if (n < 2) return 0;
        double tot = 0;
        for (int i = 0; i < n; i++) tot += Ms(L, i);
        double x = L.once ? (std::min)((std::max)(0.0, t), tot - 1) : JsMod(t, tot);
        for (int i = 0; i < n; i++) { x -= Ms(L, i); if (x < 0) return i; }
        return n - 1;
    }
    // ---- keys (csSampleKeys), on a layer's own values
    static double BaseVal(const Layer& L, int k) {
        switch (k) { case KX: return L.x; case KY: return L.y; case KZ: return L.z; case KYAW: return L.yaw; case KPITCH: return L.pitch; case KROLL: return L.roll; default: return L.scaleQq; }
    }
    static void SampleKeys(const Layer& L, double sec, double o[7]) {
        for (int k = 0; k < 7; k++) o[k] = BaseVal(L, k);
        std::vector<const Key*> ks;
        for (const Key& q : L.keys) ks.push_back(&q);
        std::stable_sort(ks.begin(), ks.end(), [](const Key* a, const Key* b) { return a->t < b->t; });
        const size_t n = ks.size();
        if (!n) return;
        auto val = [&](const Key* q, int k) { return q->has[k] ? q->v[k] : BaseVal(L, k); };
        auto put = [&](const Key* q) { for (int k = 0; k < 7; k++) o[k] = val(q, k); };
        const double first = ks[0]->t, last = ks[n - 1]->t;
        const bool wrap = L.loop > last + 1e-3;
        const double len = wrap ? L.loop : last;
        if (n == 1 || len <= 1e-4) { put(ks[0]); return; }
        const double tt = !wrap && sec > 0 && std::fabs(sec - std::floor(sec / len + 0.5) * len) < 1e-6 ? len : JsMod(JsMod((std::max)(0.0, sec), len) + len, len);
        const Key *a = nullptr, *b = nullptr;
        double ta = 0, tb = 0;
        if (tt < first) { if (!wrap) { put(ks[0]); return; } a = ks[n - 1]; b = ks[0]; ta = last - len; tb = first; }
        else if (tt >= last) { if (!wrap) { put(ks[n - 1]); return; } a = ks[n - 1]; b = ks[0]; ta = last; tb = len + first; }
        else {
            for (size_t i = 0; i + 1 < n; i++) if (tt < ks[i + 1]->t) { a = ks[i]; b = ks[i + 1]; ta = a->t; tb = b->t; break; }
            if (!a) { put(ks[n - 1]); return; }
        }
        double f = tb - ta > 1e-6 ? (std::max)(0.0, (std::min)(1.0, (tt - ta) / (tb - ta))) : 1;
        if (a->ease == "hold") f = 0;
        else if (a->ease != "linear") f = f * f * (3 - 2 * f);
        for (int k = 0; k < 7; k++) o[k] = val(a, k) + (val(b, k) - val(a, k)) * f;
    }
    // csModelT: the animation time (ms); "once": held short of its last key
    double ModelT(const Layer& L) const {
        const double lt = std::isnan(L.tOver) ? t : L.tOver;   // (thumb_floor: restarted long ago)
        if (!L.once) return lt;
        double mx = 0;
        bool any = false;
        for (const Key& k : L.keys) { mx = any ? (std::max)(mx, k.t) : k.t; any = true; }
        return (std::max)(0.0, (std::min)(lt, any ? mx * 1000 - 0.1 : 0.0));
    }
    double BobAt(const Layer& L, double tt) const {
        if (!(L.bobFrom > 0)) return std::sin(2 * kPi * (tt / 1000 / L.bobT + L.bobPhase));
        const double s = (L.once ? ModelT(L) : tt) / 1000 - L.bobFrom;
        return s <= 0 ? 0 : 1 - std::cos(2 * kPi * s / L.bobT);
    }

    // ---- relief (csSlopes, csReliefLights, csReliefAt)
    static bool Slopes(Pic& img) {
        if (img.slopesTried) return img.slopesOk;
        img.slopesTried = true;
        const int w = img.w, h = img.h;
        if (!w || !h || double(w) * h > 4096.0 * 4096.0) return false;
        const size_t N = size_t(w) * size_t(h);
        std::vector<float> A(N), Lm(N), T(N), S(N);
        for (size_t i = 0; i < N; i++) {
            A[i] = img.px[i * 4 + 3] / 255.f;
            Lm[i] = (0.30f * img.px[i * 4] + 0.59f * img.px[i * 4 + 1] + 0.11f * img.px[i * 4 + 2]) / 255.f;
        }
        auto blur = [&](std::vector<float>& v, int r) {   // box blur, rows then columns, edges clamped
            const float inv = 1.f / float(2 * r + 1);
            for (int y = 0; y < h; y++) {
                const float* row = &v[size_t(y) * size_t(w)];
                float s = 0;
                for (int k = -r; k <= r; k++) s += row[(std::max)(0, (std::min)(w - 1, k))];
                for (int x = 0; x < w; x++) {
                    T[size_t(y) * size_t(w) + size_t(x)] = s * inv;
                    s += row[(std::min)(w - 1, x + r + 1)] - row[(std::max)(0, x - r)];
                }
            }
            for (int x = 0; x < w; x++) {
                float s = 0;
                for (int k = -r; k <= r; k++) s += T[size_t((std::max)(0, (std::min)(h - 1, k))) * size_t(w) + size_t(x)];
                for (int y = 0; y < h; y++) {
                    v[size_t(y) * size_t(w) + size_t(x)] = s * inv;
                    s += T[size_t((std::min)(h - 1, y + r + 1)) * size_t(w) + size_t(x)] - T[size_t((std::max)(0, y - r)) * size_t(w) + size_t(x)];
                }
            }
        };
        std::vector<float> D = A;
        for (int i = 0; i < 3; i++) blur(D, 3);
        blur(Lm, 1);
        for (size_t i = 0; i < N; i++) S[i] = std::sqrt((std::max)(0.f, D[i])) * 0.9f + Lm[i] * A[i] * 0.35f;
        for (int p = 0; p < 4; p++) img.slope[p].assign(N, 0);
        auto at = [&](int x, int y) { return S[size_t((std::max)(0, (std::min)(h - 1, y))) * size_t(w) + size_t((std::max)(0, (std::min)(w - 1, x)))]; };
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const float gx = (at(x + 1, y) - at(x - 1, y)) * 0.5f, gy = (at(x, y - 1) - at(x, y + 1)) * 0.5f;
                float nx = -gx * 6, ny = -gy * 6;
                const float l = std::sqrt(nx * nx + ny * ny + 1);
                nx /= l; ny /= l;
                const size_t i = size_t(y) * size_t(w) + size_t(x);
                const float a = A[i], v[4] = {(std::max)(0.f, nx), (std::max)(0.f, -nx), (std::max)(0.f, ny), (std::max)(0.f, -ny)};
                for (int p = 0; p < 4; p++) img.slope[p][i] = uint8_t(std::lround((std::min)(1.f, v[p] * 1.4f) * a * 255));
            }
        img.slopesOk = true;
        return true;
    }
    bool LayerPoint(const std::string& name, double ax, double ay, double out[3]) {   // csLayerPoint
        const Layer* L = nullptr;
        for (const Layer& q : st.layers) if ((q.name.empty() ? q.image : q.name) == name && q.visible) { L = &q; break; }
        Pic* img = L ? GetPic(st, L->image) : nullptr;
        if (!img) return false;
        const Sheet sh = SheetOf(*L, *img);
        const double z = LayerZ(L->depth), k = (kCamDist - z) / kCamDist;
        const double upt = kUpt * L->scaleOr * k, w = sh.fw * upt * std::fabs(L->sxOr), h = sh.fh * upt * std::fabs(L->syOr);
        const double pitch = w + (L->repeat ? L->gapX * upt * std::fabs(L->sxOr) : 0);
        const double ox0 = L->scrollX != 0 && w > 1 ? JsMod(L->scrollX * kUpt * k * t / 1000, pitch) : 0;
        double oy = L->scrollY != 0 && h > 1 ? JsMod(L->scrollY * kUpt * k * t / 1000, h) : 0;
        if (L->bob != 0) oy += L->bob * kUpt * k * BobAt(*L, t);
        if (st.fbPrev != 0 && st.fbOn) oy += st.fbPrev * st.fbDrop * L->dropRate * k;
        double rx, ry;
        RepShift(*L, upt, w, h, pitch, rx, ry);
        const double ox = JsMod(ox0 + rx, pitch != 0 ? pitch : 1);
        const double deg = L->angle + (L->spin != 0 ? JsMod(L->spin * t / 1000, 360) : 0), ca = std::cos(deg * kPi / 180), sa = std::sin(deg * kPi / 180);
        const double mx = L->x * k + ox, my = L->y * k + oy + h / 2;
        const double dx = ax * upt * L->sxOr, dy = ay * upt * L->syOr;
        out[0] = mx + dx * ca - dy * sa; out[1] = my + dx * sa + dy * ca; out[2] = z;
        return true;
    }
    void MakeRelief() {
        if (reliefMade) return;
        reliefMade = true;
        const double tt = t / 1000;
        for (const Light& l : st.lights) {
            if (l.off) continue;
            const double sp = l.speed, ph = l.phase;
            double a = 1;
            if (l.anim == "pulse") a = 0.75 + 0.25 * std::sin(tt * 3 * sp + ph);
            else if (l.anim == "flicker") a = 0.8 + 0.2 * (0.5 + 0.5 * (0.55 * std::sin(tt * 6.3 * sp + ph) + 0.3 * std::sin(tt * 11.7 * sp + 1.3 + ph)));
            else if (l.anim == "blink") a = std::sin(tt * 3 * sp + ph) > 0 ? 1 : 0.15;
            const double k = l.intensity * a, r = l.col[0] / 255 * k, g = l.col[1] / 255 * k, b = l.col[2] / 255 * k;
            if (l.type == "key") {
                const double dx = l.x, dy = -l.y, len = std::hypot(dx, dy);
                if (len < 1e-3) continue;
                const double side = len / std::sqrt(len * len + l.depth * l.depth);
                relief.push_back({true, dx / len, dy / len, 0, 0, r * side, g * side, b * side});
            } else if (l.type == "point") {
                double p[3];
                const bool an = !l.anchor.empty() && LayerPoint(l.anchor, l.ax, l.ay, p);
                const double x = an ? p[0] : l.x + (l.anim == "sweep" ? l.swing * std::sin(tt * sp + ph) : 0);
                relief.push_back({false, x, an ? p[1] : l.y, an ? p[2] + 40 : l.depth * kBack, (std::max)(1.0, l.radius > 0 ? l.radius : 500), r, g, b});
            }
        }
    }
    void ReliefAt(double px, double py, double pz, double ca, double sa, int maxN, double A[4][3], double D[4]) const {
        std::vector<const RL*> ls;
        for (const RL& l : relief) ls.push_back(&l);
        if (maxN > 0 && int(ls.size()) > maxN) {
            std::vector<std::pair<double, const RL*>> wv;
            for (const RL* l : ls) {
                const double lum = (std::max)({l->r, l->g, l->b});
                double w = lum;
                if (!l->key) { const double d = std::sqrt((l->x - px) * (l->x - px) + (l->y - py) * (l->y - py) + (l->z - pz) * (l->z - pz) * 0.2); w = d >= l->rad ? 0 : lum * (1 - d / l->rad) * (1 - d / l->rad); }
                if (w > 0) wv.push_back({w, l});
            }
            std::stable_sort(wv.begin(), wv.end(), [](const std::pair<double, const RL*>& a, const std::pair<double, const RL*>& b) { return a.first > b.first; });
            ls.clear();
            for (size_t i = 0; i < wv.size() && int(i) < maxN; i++) ls.push_back(wv[i].second);
        }
        for (int p = 0; p < 4; p++) { A[p][0] = A[p][1] = A[p][2] = 0; D[p] = 0; }
        static const int opp[4] = {1, 0, 3, 2};
        auto add = [&](double ix, double iy, double r, double g, double b, double shade) {
            const double comp[4] = {(std::max)(0.0, ix), (std::max)(0.0, -ix), (std::max)(0.0, iy), (std::max)(0.0, -iy)};
            for (int p = 0; p < 4; p++) {
                if (comp[p] <= 0) continue;
                A[p][0] += r * comp[p]; A[p][1] += g * comp[p]; A[p][2] += b * comp[p];
                D[opp[p]] += shade * comp[p];
            }
        };
        for (const RL* l : ls) {
            if (l->key) { add(l->x * ca + l->y * sa, -l->x * sa + l->y * ca, l->r, l->g, l->b, (std::max)({l->r, l->g, l->b})); continue; }
            const double dx = l->x - px, dy = l->y - py, dz = l->z - pz, d = std::sqrt(dx * dx + dy * dy + dz * dz * 0.2);
            if (d >= l->rad) continue;
            double f = 1 - d / l->rad;
            f *= f;
            const double lat = std::hypot(dx, dy);
            if (lat < 1e-3) continue;
            const double share = lat / std::sqrt(lat * lat + dz * dz * 0.2 + 900), ux = dx / lat * share * f, uy = dy / lat * share * f;
            add(ux * ca + uy * sa, -ux * sa + uy * ca, l->r, l->g, l->b, 0);
        }
    }
    static void RepShift(const Layer& L, double upt, double w, double h, double pitch, double& x, double& y) {   // csRepShift
        x = L.repeatShiftX != 0 && L.repeat && w > 1 ? JsMod(L.repeatShiftX * upt * std::fabs(L.sxOr), pitch) : 0;
        y = L.repeatShiftY != 0 && L.repeatY && h > 1 ? JsMod(L.repeatShiftY * upt * std::fabs(L.syOr), h) : 0;
        if (y < 0) y += h;
    }

    // ---- a picture layer (csDrawLayer)
    void DrawPixelLayer(const Layer& L) {
        Pic* img = GetPic(st, L.image);
        if (!img || !L.visible) return;
        const Sheet sh = SheetOf(L, *img);
        const int f = FrameAt(L, sh.n, t);
        const double z = LayerZ(L.depth), dist = kCamDist - z, k = dist / kCamDist;
        double kv[7];
        const bool keyed = !L.keys.empty();
        if (keyed) SampleKeys(L, (L.once ? ModelT(L) : t) / 1000, kv);
        const double upt = kUpt * (keyed ? kv[KSCALE] : L.scaleOr) * k, w = sh.fw * upt * std::fabs(L.sxOr), h = sh.fh * upt * std::fabs(L.syOr);
        const double gX = L.sxOr < 0 ? -1 : 1, gY = L.syOr < 0 ? -1 : 1;
        const double pitch = w + (L.repeat ? L.gapX * upt * std::fabs(L.sxOr) : 0);
        double ox = L.scrollX != 0 && w > 1 ? JsMod(L.scrollX * kUpt * k * t / 1000, pitch) : 0;
        double oy = L.scrollY != 0 && h > 1 ? JsMod(L.scrollY * kUpt * k * t / 1000, h) : 0;
        if (L.bob != 0) oy += L.bob * kUpt * k * BobAt(L, t);
        const double fbOy = st.fbPrev != 0 && st.fbOn ? st.fbPrev * st.fbDrop * L.dropRate * k : 0;   // (cs.fbPrev: the preview's floor-break floor; 0 for thumb.png)
        oy += fbOy;
        double rsx, shY;
        RepShift(L, upt, w, h, pitch, rsx, shY);
        ox = JsMod(ox + rsx, pitch != 0 ? pitch : 1);
        const double deg = L.angle + (L.spin != 0 ? JsMod(L.spin * t / 1000, 360) : 0), ca = std::cos(deg * kPi / 180), sa = std::sin(deg * kPi / 180);
        // the picture: csTinted (tint x brightness, multiplied in)
        Paint src;
        src.rgba = img->px.data(); src.w = img->w; src.h = img->h;
        {
            std::string tint = L.tint.empty() ? std::string("#ffffff") : L.tint;
            std::string low = tint;
            for (char& c : low) c = char(tolower(uint8_t(c)));
            const double br = L.bright;
            if (!(low == "#ffffff" && br >= 1)) {
                double c3[3];
                HexW(tint, c3);
                for (int q = 0; q < 3; q++) src.k[q] = (std::max)(0.0, (std::min)(255.0, std::round(c3[q] * br))) / 255;
                src.tintMix = true;
            }
        }
        const double cx = (keyed ? kv[KX] : L.x) * k + ox, yb = (keyed ? kv[KY] : L.y) * k + oy;
        const double halfView = 1400 + 1.2 * dist / (std::max)(0.2, cam.p00);
        double first = 0, last = 0, rFirst = 0, rLast = 0;
        if (L.repeat && w > 1) { first = -std::ceil((halfView + cx) / pitch) - 1; last = std::ceil((halfView - cx) / pitch) + 1; }
        if (L.repeatY && h > 1) {
            const double lo = -400 * k - halfView * 0.6, hi = 1600 * k + halfView * 0.6;
            rFirst = std::floor((lo - yb) / h) - 1; rLast = std::ceil((hi - yb) / h) + 1;
        }
        if (!(last - first < 4000) || !(rLast - rFirst < 4000)) return;   // (a broken layer: thousands of copies)
        const int cell = L.order.empty() ? f : int(L.order[size_t((std::min)(f, int(L.order.size()) - 1))]);
        double csx, csy, csw, csh, cdx = 0, cdy = 0;
        if (sh.boxed) {
            const std::vector<double>& b = L.boxes[size_t((std::max)(0, (std::min)(cell, int(L.boxes.size()) - 1)))];
            csx = b[0]; csy = b[1]; csw = b[2]; csh = b[3]; cdx = b[4]; cdy = b[5];
            if (!csw || !csh) return;
        } else { csx = (cell % sh.cols) * sh.fw; csy = std::floor(double(cell) / sh.cols) * sh.fh; csw = sh.fw; csh = sh.fh; }
        double ga = L.opacityHas ? L.opacity : 1;
        bool lighter = L.additive;
        const double rad = std::hypot(w, h) / 2;
        const double ext = L.extrude * kUpt, copies = (rLast - rFirst + 1) * (last - first + 1);
        const bool slopes = L.normals && L.tilt == 0 && Slopes(*img);
        if (slopes) MakeRelief();
        const bool sm = L.extrudeSmooth;
        const double tilt = L.tilt;
        const bool tilted = std::fabs(tilt) > 0.01;
        const double tc = std::cos(tilt * kPi / 180), ts = std::sin(tilt * kPi / 180);
        const double hinge = L.y * k + h + fbOy;
        int slices = tilted ? 0 : ext > 0.5 ? int((std::max)(1.0, (std::min)({sm ? 72.0 : 16.0, std::ceil(ext / (sm ? 1.2 : 5)), std::floor((sm ? 960.0 : 240.0) / (std::max)(1.0, copies))}))) : 0;
        if (slices > 1) {
            const double r = std::hypot(w / 2 + 1400, h / 2 + 800), px = r * ext / (dist * (dist + ext)) * 640 * (std::max)(0.05, cam.p00);
            slices = int((std::max)(1.0, (std::min)(double(slices), std::ceil(px / (sm ? 1 : 4)))));
        }
        const int clip0[4] = {cv.cx0, cv.cy0, cv.cx1, cv.cy1};
        const bool cut = L.overFloor && L.floorCut && L.depth < 0 && st.floorStyle == "perspective" && !tilted;
        if (cut) { double gx, gy; Proj(0, 0, z, gx, gy); cv.cy1 = (std::min)(cv.cy1, (std::max)(0, int(std::lround(gy)))); }
        {   // floorBreak "repeatYPerFloor"
            const double span = st.fbOn && st.fbRepeatYPerFloor && L.repeatY && h > 1 ? st.fbDrop * L.dropRate * k : 0;
            if (span > 1) {
                rFirst = (std::max)(rFirst, shY > 0 ? -1.0 : 0.0); rLast = (std::min)(rLast, std::ceil(span / h) - 1);
                if (!tilted && std::fabs(deg) < 1e-4) {
                    double tx, ty, bx, by = cv.H;
                    Proj(0, yb + span, z, tx, ty);
                    if (shY > 0) Proj(0, yb, z, bx, by);
                    cv.cy0 = (std::max)(cv.cy0, int(std::lround(ty))); cv.cy1 = (std::min)(cv.cy1, int(std::lround(by)));
                }
            }
        }
        for (double r = rFirst; r <= rLast; r++) {
            const double y0 = yb + shY + r * h, y1 = y0 + h, my = (y0 + y1) / 2;
            double tx_, ay, bx_, by;
            Proj(0, my + rad, z, tx_, ay); Proj(0, my - rad, z, bx_, by);
            if (!tilted && (by < 0 || ay > cv.H)) continue;
            for (double i = first; i <= last; i++) {
                const double x0 = cx - w / 2 + i * pitch, mx = x0 + w / 2;
                double ax, a_y, bx, b_y;
                Proj(mx - rad, my, z, ax, a_y); Proj(mx + rad, my, z, bx, b_y);
                if (!tilted && (bx < 0 || ax > cv.W)) continue;
                auto Wp = [&](double dx, double dy, double zz, double o[3]) {
                    const double X = mx + dx * ca - dy * sa, Y = my + dx * sa + dy * ca;
                    if (!tilted) { o[0] = X; o[1] = Y; o[2] = zz; return; }
                    const double dd = hinge - Y;
                    o[0] = X; o[1] = hinge - dd * tc; o[2] = zz + dd * ts;
                };
                auto P = [&](double dx, double dy, double zz, double o[2]) { double q[3]; Wp(dx, dy, zz, q); Proj(q[0], q[1], q[2], o[0], o[1]); };
                auto face = [&](double zz, const Paint& pic) {
                    if (tilted && !sh.boxed) {
                        int N = 32;
                        {
                            double qa[3], qb[3];
                            Wp(0, h / 2, zz, qa); Wp(0, -h / 2, zz, qb);
                            if (qa[2] < kCamDist - 40 && qb[2] < kCamDist - 40) {
                                double pa[2], pb[2];
                                P(0, h / 2 * gY, zz, pa); P(0, -h / 2 * gY, zz, pb);
                                N = int((std::max)(32.0, (std::min)(256.0, std::ceil(std::fabs(pa[1] - pb[1]) / 3))));
                            } else N = 256;
                        }
                        for (int j = 0; j < N; j++) {
                            const double dyT = h / 2 - j * h / N, dyB = dyT - h / N;
                            double qa[3], qb[3];
                            Wp(0, dyT, zz, qa); Wp(0, dyB, zz, qb);
                            if (qa[2] > kCamDist - 40 || qb[2] > kCamDist - 40) continue;
                            double tl[2], tr[2], bl[2];
                            P(-w / 2 * gX, dyT * gY, zz, tl); P(w / 2 * gX, dyT * gY, zz, tr); P(-w / 2 * gX, dyB * gY, zz, bl);
                            const double sh2 = sh.fh / N;
                            const double M[6] = {(tr[0] - tl[0]) / sh.fw, (tr[1] - tl[1]) / sh.fw, (bl[0] - tl[0]) / sh2, (bl[1] - tl[1]) / sh2, tl[0], tl[1]};
                            const double ew = std::hypot(tr[0] - tl[0], tr[1] - tl[1]), eh = std::hypot(bl[0] - tl[0], bl[1] - tl[1]);
                            DrawImage(cv, pic, csx, csy + j * sh2, sh.fw, sh2, M, 0, 0, sh.fw + 0.5 * sh.fw / (std::max)(1.0, ew), sh2 + 0.75 * sh2 / (std::max)(0.5, eh), ga, lighter);
                        }
                        return;
                    }
                    double tl[2], tr[2], bl[2];
                    P(-w / 2 * gX, h / 2 * gY, zz, tl); P(w / 2 * gX, h / 2 * gY, zz, tr); P(-w / 2 * gX, -h / 2 * gY, zz, bl);
                    const double M[6] = {(tr[0] - tl[0]) / sh.fw, (tr[1] - tl[1]) / sh.fw, (bl[0] - tl[0]) / sh.fh, (bl[1] - tl[1]) / sh.fh, tl[0], tl[1]};
                    const double ew = std::hypot(tr[0] - tl[0], tr[1] - tl[1]), eh = std::hypot(bl[0] - tl[0], bl[1] - tl[1]);
                    if (sh.boxed) { DrawImage(cv, pic, csx, csy, csw, csh, M, cdx, cdy, csw + 0.5 * sh.fw / (std::max)(1.0, ew), csh + 0.5 * sh.fh / (std::max)(1.0, eh), ga, lighter); return; }
                    DrawImage(cv, pic, csx, csy, sh.fw, sh.fh, M, 0, 0, sh.fw + 0.5 * sh.fw / (std::max)(1.0, ew), sh.fh + 0.5 * sh.fh / (std::max)(1.0, eh), ga, lighter);
                };
                auto hazeSil = [&]() { Paint p = src; p.flat = true; p.tintMix = false; HazeCol(p.k); return p; };
                if (slices) {   // thickness: darker copies behind, far first
                    const bool hs = !L.noHaze && HazeF(z - ext) > 0.004;
                    for (int s = slices; s >= 1; s--) {
                        const double zz = z - ext * s / slices;
                        const int q = int((std::max)(0.0, (std::min)(32.0, std::round(L.extrudeShade * (1 - 0.3 * s / slices) * 32))));
                        Paint dk = src;
                        if (q < 32) for (int c = 0; c < 3; c++) dk.k[c] *= q / 32.0;
                        face(zz, dk);
                        if (hs) { const double op = ga; ga = op * HazeF(zz); face(zz, hazeSil()); ga = op; }
                    }
                }
                face(z, src);
                if (slopes) {   // relief (normal map) with the lights at the copy's centre
                    double RA[4][3], RD[4];
                    ReliefAt(mx, my, z, deg != 0 ? ca : 1, deg != 0 ? sa : 0, int(L.normalLights), RA, RD);
                    const double op = ga, str = L.normalStr;
                    for (int p = 0; p < 4; p++) {
                        const double d = RD[p] * 0.45 * str;
                        if (d > 0.01) {
                            ga = (std::min)(1.0, d) * op;
                            Paint m; m.mask = img->slope[p].data(); m.w = img->w; m.h = img->h; m.flat = true; m.k[0] = m.k[1] = m.k[2] = 0;
                            face(z, m);
                        }
                    }
                    lighter = true;
                    for (int p = 0; p < 4; p++) {
                        const double lr = RA[p][0] * 0.6 * str, lg = RA[p][1] * 0.6 * str, lb = RA[p][2] * 0.6 * str, m = (std::max)({lr, lg, lb});
                        if (m > 0.01) {
                            ga = (std::min)(1.0, m) * op;
                            auto q16 = [](double v) { return (std::max)(0.0, (std::min)(16.0, std::round(v * 16))); };
                            Paint pm; pm.mask = img->slope[p].data(); pm.w = img->w; pm.h = img->h; pm.flat = true;
                            pm.k[0] = q16(lr / m) * 255 / 16; pm.k[1] = q16(lg / m) * 255 / 16; pm.k[2] = q16(lb / m) * 255 / 16;
                            face(z, pm);
                        }
                    }
                    lighter = false;   // (the editor sets source-over here, for the rest of the layer too)
                    ga = op;
                }
                {   // haze
                    const double hf = L.noHaze ? 0 : HazeF(z);
                    if (hf > 0.004) { const double op = ga; ga = op * hf; face(z, hazeSil()); ga = op; }
                }
            }
        }
        cv.cx0 = clip0[0]; cv.cy0 = clip0[1]; cv.cx1 = clip0[2]; cv.cy1 = clip0[3];
    }

    // ---- models
    static void Rot(double yaw, double pitch, double roll, double R[9]) {   // Ry(yaw) * Rx(pitch) * Rz(roll)
        const double d = kPi / 180, cy = std::cos(yaw * d), sy = std::sin(yaw * d), cp = std::cos(pitch * d), sp = std::sin(pitch * d), cr = std::cos(roll * d), sr = std::sin(roll * d);
        const double A[9] = {cy, 0, sy, 0, 1, 0, -sy, 0, cy}, B[9] = {1, 0, 0, 0, cp, -sp, 0, sp, cp}, C[9] = {cr, -sr, 0, sr, cr, 0, 0, 0, 1};
        double BC[9];
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) BC[i * 3 + j] = B[i * 3] * C[j] + B[i * 3 + 1] * C[3 + j] + B[i * 3 + 2] * C[6 + j];
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) R[i * 3 + j] = A[i * 3] * BC[j] + A[i * 3 + 1] * BC[3 + j] + A[i * 3 + 2] * BC[6 + j];
    }
    static void MulM(const double A[12], const double B[12], double O[12]) {
        double r[12];
        for (int i = 0; i < 3; i++) {
            for (int c = 0; c < 3; c++) r[i * 4 + c] = A[i * 4] * B[c] + A[i * 4 + 1] * B[4 + c] + A[i * 4 + 2] * B[8 + c];
            r[i * 4 + 3] = A[i * 4] * B[3] + A[i * 4 + 1] * B[7] + A[i * 4 + 2] * B[11] + A[i * 4 + 3];
        }
        memcpy(O, r, sizeof r);
    }
    static void InvM(const double m[12], double r[12]) {
        const double c00 = m[5] * m[10] - m[6] * m[9], c01 = m[6] * m[8] - m[4] * m[10], c02 = m[4] * m[9] - m[5] * m[8], det = m[0] * c00 + m[1] * c01 + m[2] * c02;
        if (std::fabs(det) < 1e-12) { const double I[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}; memcpy(r, I, sizeof I); return; }
        const double id = 1 / det;
        const double q[12] = {c00 * id, (m[2] * m[9] - m[1] * m[10]) * id, (m[1] * m[6] - m[2] * m[5]) * id, 0,
                              c01 * id, (m[0] * m[10] - m[2] * m[8]) * id, (m[2] * m[4] - m[0] * m[6]) * id, 0,
                              c02 * id, (m[1] * m[8] - m[0] * m[9]) * id, (m[0] * m[5] - m[1] * m[4]) * id, 0};
        memcpy(r, q, sizeof q);
        for (int i = 0; i < 3; i++) r[i * 4 + 3] = -(r[i * 4] * m[3] + r[i * 4 + 1] * m[7] + r[i * 4 + 2] * m[11]);
    }
    static void PoseMat(const Layer& L, double sec, bool rest, double O[12], double fbDy = 0) {   // csPoseMat (fbDy: csFbModelDy)
        double v[7];
        SampleKeys(L, rest ? 0 : sec, v);
        if (!rest) v[KY] += fbDy;
        double yaw = v[KYAW], pitch = v[KPITCH], roll = v[KROLL], by = 0;
        if (!rest) {
            yaw += JsMod(L.spin * sec, 360); pitch += JsMod(L.spinX * sec, 360); roll += JsMod(L.spinZ * sec, 360);
            if (L.bob != 0) by = L.bob * kUpt * std::sin(2 * kPi * (sec / L.bobT + L.bobPhase));
            if (L.clock == "minute" || L.clock == "hour") {   // a clock hand at the PC's time
                const std::time_t now = std::time(nullptr);
                std::tm tmv{};
#if defined(_WIN32)
                localtime_s(&tmv, &now);
#else
                localtime_r(&now, &tmv);
#endif
                pitch += L.clock == "minute" ? tmv.tm_min * 6 : ((tmv.tm_hour % 12) * 60 + tmv.tm_min) / 2.0;
            }
        }
        const double zc = LayerZ(std::isnan(L.depth) ? -1 : L.depth) + v[KZ], k = L.worldPose ? 1 : (kCamDist - zc) / kCamDist, s = v[KSCALE] * k;
        double R[9];
        Rot(yaw, pitch, roll, R);
        const double q[12] = {R[0] * s, R[1] * s, R[2] * s, v[KX] * k, R[3] * s, R[4] * s, R[5] * s, (v[KY] + by) * k, R[6] * s, R[7] * s, R[8] * s, zc};
        memcpy(O, q, sizeof q);
    }
    void ModelWorld(const Layer& L, double sec, double W[12]) const {   // csParents + csModelWorld
        std::vector<const Layer*> ps;
        std::vector<const Layer*> seen{&L};
        std::string pid = L.parent;
        while (!pid.empty() && ps.size() < 8) {
            const Layer* P = nullptr;
            for (const Layer& q : st.layers) if (q.isModel && q.id == pid) { P = &q; break; }
            if (!P || std::find(seen.begin(), seen.end(), P) != seen.end()) break;
            seen.push_back(P);
            ps.insert(ps.begin(), P);
            pid = P->parent;
        }
        const double I[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
        memcpy(W, I, sizeof I);
        auto fbDy = [&](const Layer& M) { return st.fbOn && st.fbMoveModels && st.fbPrev != 0 ? st.fbPrev * st.fbDrop * M.dropRate : 0.0; };   // (csFbModelDy: on the top parent only)
        for (size_t q = 0; q < ps.size(); q++) {
            const Layer* P = ps[q];
            double a[12], b[12], inv[12], ab[12];
            PoseMat(*P, sec, false, a, q == 0 ? fbDy(*P) : 0.0);
            PoseMat(*P, 0, true, b);
            InvM(b, inv);
            MulM(a, inv, ab);
            MulM(W, ab, W);
        }
        double own[12];
        PoseMat(L, sec, false, own, ps.empty() ? fbDy(L) : 0.0);
        MulM(W, own, W);
    }
    struct VOut { double w[3], col[3], uv[2]; };
    void ModelLights(std::vector<std::array<double, 6>>& keys, std::vector<std::array<double, 7>>& pts, double amb[3]) const {   // csModelLights
        bool haveAmb = false;
        amb[0] = amb[1] = amb[2] = 0;
        for (const Light& l : st.lights) {
            if (l.off) continue;
            const double k = l.intensity, col[3] = {l.col[0] / 255 * k, l.col[1] / 255 * k, l.col[2] / 255 * k};
            if (l.type == "key") {
                const double x = l.x, y = -l.y, z = l.depth, n = std::sqrt(x * x + y * y + z * z);
                if (n > 1e-4) keys.push_back({x / n, y / n, z / n, col[0], col[1], col[2]});
            } else if (l.type == "ambient") { haveAmb = true; for (int q = 0; q < 3; q++) amb[q] += col[q]; }
            else if (l.type == "point") pts.push_back({l.x, l.y, l.depth * kBack, (std::max)(1.0, l.radius > 0 ? l.radius : 600), col[0], col[1], col[2]});
        }
        if (!haveAmb) amb[0] = amb[1] = amb[2] = 0.45;
        if (keys.empty()) keys.push_back({-0.4, 0.7, 0.6, 0.7, 0.7, 0.7});
    }
    void ModelVerts(const Layer& L, const Model& m, double tms, std::vector<VOut>& out) {   // csModelVerts (+ csPoseState)
        const double sec = tms / 1000;
        double M[12];
        ModelWorld(L, sec, M);
        const double lt = L.light;
        // poses: other OBJs of the same vertices, each for its poseMs
        const std::vector<MVert>* mv = &m.v;
        const std::vector<MVert>* nv = nullptr;
        double pf = 0;
        if (!L.poses.empty()) {
            std::vector<const Model*> meshes{&m};
            bool ok = true;
            for (const std::string& f : L.poses) { const Model* pm = GetModel(st, f); if (!pm) { ok = false; break; } meshes.push_back(pm); }
            if (ok) {
                const size_t n = meshes.size();
                std::vector<double> ends;
                double acc = 0;
                for (size_t k = 0; k < n; k++) {
                    double d = 100;
                    if (!L.poseMs.empty()) { const double v = L.poseMs[(std::min)(k, L.poseMs.size() - 1)]; d = (std::max)(1.0, (std::min)(60000.0, (v != 0 && !std::isnan(v)) ? v : 100)); }
                    acc += d;
                    ends.push_back(acc);
                }
                const double tt = JsMod(sec * 1000, acc);
                size_t k = 0;
                while (k + 1 < n && tt >= ends[k]) k++;
                const double t0 = k ? ends[k - 1] : 0;
                const Model *cur = meshes[k], *nxt = meshes[(k + 1) % n];
                mv = &cur->v;
                nv = L.poseBlend && nxt->v.size() == cur->v.size() ? &nxt->v : nullptr;
                pf = (tt - t0) / (std::max)(1.0, ends[k] - t0);
            }
        }
        const double wave = L.wave, wph = 2 * kPi * JsMod(sec / L.waveT, 1), wst = L.waveStep * kPi / 180;
        const double su = JsMod(L.uvScrollU * sec, 1), sv = JsMod(L.uvScrollV * sec, 1);
        const double pulseF = L.pulse > 0 ? 1 - L.pulse * (1 - std::pow(0.5 + 0.5 * std::sin(2 * kPi * (sec / L.pulseT + L.pulsePhase)), (std::max)(1.0, L.pulsePow))) : 1;
        const double zg = (std::max)(0.0, (std::min)(5.0, L.zoomGrow)), gx = L.zoomGrowX, gy = L.zoomGrowY, gz = L.zoomGrowAtZ;
        double gkx = 1, gky = 1, gkz = 1, gDark = 0;
        if (zg > 0) {
            const double kk = (std::max)(1.0, zoomForGrow * zg), ramp = (std::max)(0.0, (std::min)(1.0, (kk - 1) / (std::max)(0.01, 3 * zg - 1)));
            if (L.zoomGrowZ) { const double kw = kk * (1 + (L.zoomGrowWide - 1) * ramp); gky = kk; gkx = gkz = kw; } else gkx = gky = kk;
            if (!L.zoomDark.empty()) gDark = ramp;
        }
        double zdc[3] = {0, 0, 0};
        if (gDark > 0) { static const double z0[3] = {255, 255, 255}; Hex(L.zoomDark, zdc, z0); }
        const double zf = L.zoomDarkFrom, zt = L.zoomDarkTo;
        std::vector<std::array<double, 6>> lkeys;
        std::vector<std::array<double, 7>> lpts;
        double amb[3] = {0, 0, 0};
        if (lt > 0) ModelLights(lkeys, lpts, amb);
        double hz[3] = {0, 0, 0};
        const bool hzOn = !L.noHaze && st.haze.on && st.haze.amount > 0;
        if (hzOn) HazeCol(hz);
        double tn[3];
        HexW(L.tint, tn);
        const double tint[3] = {tn[0] / 255 * L.bright, tn[1] / 255 * L.bright, tn[2] / 255 * L.bright};
        const double S[3] = {L.scaleX, L.scaleY, L.scaleZ};
        out.resize(mv->size());
        for (size_t vi = 0; vi < mv->size(); vi++) {
            const MVert& q = (*mv)[vi];
            double qp[3] = {q.p[0], q.p[1], q.p[2]}, qq[3] = {q.n[0], q.n[1], q.n[2]};
            if (nv && pf > 0) { const MVert& q2 = (*nv)[vi]; for (int i = 0; i < 3; i++) { qp[i] += (q2.p[i] - q.p[i]) * pf; qq[i] += (q2.n[i] - q.n[i]) * pf; } }
            double p[3] = {qp[0] * S[0], (wave != 0 ? qp[1] + wave * std::sin(wph + wst * q.vi) : qp[1]) * S[1], qp[2] * S[2]};
            const double myRaw = p[1], qn[3] = {qq[0] / S[0], qq[1] / S[1], qq[2] / S[2]};
            if (zg > 0) {
                if (L.zoomGrowZ) { p[0] = gx + (p[0] - gx) * gkx; p[1] = gy + (p[1] - gy) * gky; p[2] = gz + (p[2] - gz) * gkz; }
                else { p[0] = gx + (p[0] - gx) * gkx; p[1] = gy + (p[1] - gy) * gky; }
            }
            VOut& o = out[vi];
            for (int r = 0; r < 3; r++) o.w[r] = M[r * 4] * p[0] + M[r * 4 + 1] * p[1] + M[r * 4 + 2] * p[2] + M[r * 4 + 3];
            double n[3];
            for (int r = 0; r < 3; r++) n[r] = M[r * 4] * qn[0] + M[r * 4 + 1] * qn[1] + M[r * 4 + 2] * qn[2];
            const double nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (nl > 1e-12) for (double& c : n) c /= nl;
            double l[3] = {1, 1, 1};
            if (lt > 0) {
                double c[3] = {amb[0], amb[1], amb[2]};
                for (const auto& kd : lkeys) { const double d = (std::max)(0.0, n[0] * kd[0] + n[1] * kd[1] + n[2] * kd[2]); for (int i = 0; i < 3; i++) c[i] += d * kd[3 + i]; }
                for (const auto& pl : lpts) {
                    const double dx = pl[0] - o.w[0], dy = pl[1] - o.w[1], dz = pl[2] - o.w[2], dd = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (dd >= pl[3] || dd < 1e-3) continue;
                    const double a = (1 - dd / pl[3]) * (1 - dd / pl[3]) * (std::max)(0.0, (n[0] * dx + n[1] * dy + n[2] * dz) / dd);
                    for (int i = 0; i < 3; i++) c[i] += a * pl[4 + i];
                }
                for (int i = 0; i < 3; i++) l[i] = (std::min)(1.6, (1 - lt) + lt * c[i]);
            }
            for (int i = 0; i < 3; i++) o.col[i] = (std::min)(255.0, q.c[i] * 255 * tint[i] * l[i] * pulseF);
            if (gDark > 0) {
                const double s = zt > zf ? (std::max)(0.0, (std::min)(1.0, (myRaw - zf) / (zt - zf))) : 1, a = gDark * s * s * (3 - 2 * s);
                for (int i = 0; i < 3; i++) o.col[i] += (zdc[i] - o.col[i]) * a;
            }
            if (hzOn) { const double fh = HazeF(o.w[2]); if (fh > 0.004) for (int i = 0; i < 3; i++) o.col[i] = o.col[i] * (1 - fh) + hz[i] * fh; }
            o.uv[0] = q.uv[0] + su; o.uv[1] = q.uv[1] + sv;
        }
    }
    // csModelTex: the colour texture, with a normal / height map's bumps baked in for the model's own turn
    const Pic* ModelTex(const Layer& L, const Model& m) {
        Pic* img = GetPic(st, L.image);
        if (!img) return nullptr;
        Pic* nimg = GetPic(st, L.normalMap);
        Pic* himg = nimg ? nullptr : GetPic(st, L.heightMap);
        if (!nimg && !himg) return img;
        auto it = st.baked.find(L.idx);
        if (it != st.baked.end()) return it->second.get();
        auto bk = std::make_unique<Pic>();
        bk->w = img->w; bk->h = img->h; bk->px = img->px;
        const int W = bk->w, H = bk->h;
        double R[9];
        Rot(L.yaw, L.pitch, L.roll, R);
        std::vector<std::array<double, 6>> keys;
        std::vector<std::array<double, 7>> pts;
        double amb[3];
        ModelLights(keys, pts, amb);
        const Pic& nm = nimg ? *nimg : *himg;
        const double bump = L.bump;
        auto tsN = [&](double u, double v, double o[3]) {
            if (nimg) {
                const int x = (std::max)(0, (std::min)(nm.w - 1, int(std::floor(u * nm.w)))), y = (std::max)(0, (std::min)(nm.h - 1, int(std::floor(v * nm.h))));
                const size_t i = (size_t(y) * size_t(nm.w) + size_t(x)) * 4;
                o[0] = nm.px[i] / 127.5 - 1; o[1] = nm.px[i + 1] / 127.5 - 1; o[2] = nm.px[i + 2] / 127.5 - 1;
            } else {
                auto hh = [&](int x, int y) { x = (std::max)(0, (std::min)(nm.w - 1, x)); y = (std::max)(0, (std::min)(nm.h - 1, y)); const size_t i = (size_t(y) * size_t(nm.w) + size_t(x)) * 4; return (nm.px[i] + nm.px[i + 1] + nm.px[i + 2]) / 765.0; };
                const int x = int(std::floor(u * nm.w)), y = int(std::floor(v * nm.h));
                o[0] = -(hh(x + 1, y) - hh(x - 1, y)) * 4 * bump; o[1] = (hh(x, y + 1) - hh(x, y - 1)) * 4 * bump; o[2] = 1;
            }
            const double l = std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
            if (l > 1e-5) for (int k = 0; k < 3; k++) o[k] /= l; else { o[0] = 0; o[1] = 0; o[2] = 1; }
        };
        std::vector<float> lit(size_t(W) * size_t(H) * 3, -1.f);
        const auto& V = m.v;
        for (size_t i = 0; i + 2 < V.size(); i += 3) {
            const MVert &A = V[i], &B = V[i + 1], &C = V[i + 2];
            double e1[3], e2[3];
            for (int k = 0; k < 3; k++) { e1[k] = B.p[k] - A.p[k]; e2[k] = C.p[k] - A.p[k]; }
            const double du1 = B.uv[0] - A.uv[0], dv1 = B.uv[1] - A.uv[1], du2 = C.uv[0] - A.uv[0], dv2 = C.uv[1] - A.uv[1], det = du1 * dv2 - du2 * dv1;
            if (std::fabs(det) < 1e-12) continue;
            double Tg[3], Bt[3];
            for (int k = 0; k < 3; k++) { Tg[k] = (e1[k] * dv2 - e2[k] * dv1) / det; Bt[k] = -(e2[k] * du1 - e1[k] * du2) / det; }
            const double x0 = A.uv[0] * W, y0 = A.uv[1] * H, x1 = B.uv[0] * W, y1 = B.uv[1] * H, x2 = C.uv[0] * W, y2 = C.uv[1] * H;
            const double area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
            if (std::fabs(area) < 1e-6) continue;
            const int bx0 = (std::max)(0, int(std::floor((std::min)({x0, x1, x2}))) - 1), bx1 = (std::min)(W - 1, int(std::ceil((std::max)({x0, x1, x2}))) + 1);
            const int by0 = (std::max)(0, int(std::floor((std::min)({y0, y1, y2}))) - 1), by1 = (std::min)(H - 1, int(std::ceil((std::max)({y0, y1, y2}))) + 1);
            const double eps = -1.5 / (std::max)(1.0, std::sqrt(std::fabs(area)));
            for (int y = by0; y <= by1; y++)
                for (int x = bx0; x <= bx1; x++) {
                    const double px = x + 0.5, py = y + 0.5;
                    const double w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / area, w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / area, w0 = 1 - w1 - w2;
                    if (w0 < eps || w1 < eps || w2 < eps) continue;
                    double n[3];
                    for (int k = 0; k < 3; k++) n[k] = A.n[k] * w0 + B.n[k] * w1 + C.n[k] * w2;
                    const double nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                    if (nl < 1e-6) continue;
                    for (double& c : n) c /= nl;
                    const double dd = Tg[0] * n[0] + Tg[1] * n[1] + Tg[2] * n[2];
                    double tg[3] = {Tg[0] - n[0] * dd, Tg[1] - n[1] * dd, Tg[2] - n[2] * dd};
                    const double tl = std::sqrt(tg[0] * tg[0] + tg[1] * tg[1] + tg[2] * tg[2]);
                    if (tl < 1e-6) continue;
                    for (double& c : tg) c /= tl;
                    double bt[3] = {n[1] * tg[2] - n[2] * tg[1], n[2] * tg[0] - n[0] * tg[2], n[0] * tg[1] - n[1] * tg[0]};
                    if (bt[0] * Bt[0] + bt[1] * Bt[1] + bt[2] * Bt[2] < 0) for (double& c : bt) c = -c;
                    double ts[3];
                    tsN((x + 0.5) / W, (y + 0.5) / H, ts);
                    double o[3], wn[3], gn[3];
                    for (int k = 0; k < 3; k++) o[k] = tg[k] * ts[0] + bt[k] * ts[1] + n[k] * ts[2];
                    for (int r = 0; r < 3; r++) { wn[r] = R[r * 3] * o[0] + R[r * 3 + 1] * o[1] + R[r * 3 + 2] * o[2]; gn[r] = R[r * 3] * n[0] + R[r * 3 + 1] * n[1] + R[r * 3 + 2] * n[2]; }
                    double c[3] = {amb[0], amb[1], amb[2]}, g[3] = {amb[0], amb[1], amb[2]};
                    for (const auto& kd : keys) {
                        const double a = (std::max)(0.0, wn[0] * kd[0] + wn[1] * kd[1] + wn[2] * kd[2]), b = (std::max)(0.0, gn[0] * kd[0] + gn[1] * kd[1] + gn[2] * kd[2]);
                        for (int q = 0; q < 3; q++) { c[q] += a * kd[3 + q]; g[q] += b * kd[3 + q]; }
                    }
                    for (int q = 0; q < 3; q++) lit[(size_t(y) * size_t(W) + size_t(x)) * 3 + size_t(q)] = float((std::min)(1.6, c[q] / (std::max)(0.15, g[q])));
                }
        }
        for (size_t i = 0; i < size_t(W) * size_t(H); i++)
            if (lit[i * 3] >= 0) for (int q = 0; q < 3; q++) bk->px[i * 4 + size_t(q)] = uint8_t((std::min)(255.0, std::round(bk->px[i * 4 + size_t(q)] * double(lit[i * 3 + size_t(q)]))));
        Pic* r = bk.get();
        st.baked[L.idx] = std::move(bk);
        return r;
    }
    // csDrawModel as csDrawModelGpu draws it: the frame's shared depth (solid models write it), texels clamped inside
    // 0..1 and repeating past it, alpha < 8 = a hole, back faces dropped unless two-sided, then laid on with the
    // layer's opacity (or added).
    void DrawModel(const Layer& L) {
        if (!L.visible) return;
        const Model* m = GetModel(st, L.model);
        if (!m) return;
        const double now = ModelT(L);
        const Pic* tex = ModelTex(L, *m);
        std::vector<VOut> verts;
        ModelVerts(L, *m, now, verts);
        if (L.overFloor && L.floorCut && L.depth < 0 && st.floorStyle == "perspective") CutFloor(verts);
        const double kFar = 200000;   // (csMG's depth range)
        const int W = cv.W, H = cv.H;
        const bool solid = (!L.opacityHas || L.opacity >= 1) && !L.additive, dtest = L.depthTest;
        if (mbuf.size() != size_t(W) * size_t(H) * 4) mbuf.assign(size_t(W) * size_t(H) * 4, 0.f);
        int bx0 = W, by0 = H, bx1 = -1, by1 = -1;   // what this model touched
        struct CV { double cx, cy, w, col[3], uv[2]; };
        struct SV { double x, y, z, iw, col[3], uv[2]; };
        for (size_t i = 0; i + 2 < verts.size(); i += 3) {
            CV in[8], tmp[8];
            int n = 3;
            for (int k = 0; k < 3; k++) {
                const VOut& v = verts[i + size_t(k)];
                const double vx = v.w[0] - cam.x, vy = v.w[1] - cam.y, vz = v.w[2] - kCamDist;
                in[k] = {vx * cam.p00, vy * cam.p11 + vz * cam.m9, -vz, {v.col[0], v.col[1], v.col[2]}, {v.uv[0], v.uv[1]}};
            }
            // clip at the near plane (w >= 1) and the far one (w <= FAR + 1), as the GPU does
            for (int plane = 0; plane < 2 && n >= 3; plane++) {
                auto dist = [&](const CV& c) { return plane == 0 ? c.w - 1 : (kFar + 1) - c.w; };
                int m2 = 0;
                for (int k = 0; k < n; k++) {
                    const CV &a = in[k], &b = in[(k + 1) % n];
                    const double da = dist(a), db = dist(b);
                    if (da >= 0) tmp[m2++] = a;
                    if ((da >= 0) != (db >= 0)) {
                        const double f = da / (da - db);
                        CV c;
                        c.cx = a.cx + (b.cx - a.cx) * f; c.cy = a.cy + (b.cy - a.cy) * f; c.w = a.w + (b.w - a.w) * f;
                        for (int q = 0; q < 3; q++) c.col[q] = a.col[q] + (b.col[q] - a.col[q]) * f;
                        for (int q = 0; q < 2; q++) c.uv[q] = a.uv[q] + (b.uv[q] - a.uv[q]) * f;
                        tmp[m2++] = c;
                    }
                }
                n = m2;
                for (int k = 0; k < n; k++) in[k] = tmp[k];
            }
            if (n < 3) continue;
            SV s[8];
            for (int k = 0; k < n; k++) {
                const CV& c = in[k];
                s[k].x = (c.cx / c.w + 1) / 2 * W; s[k].y = (1 - c.cy / c.w) / 2 * H; s[k].z = c.w; s[k].iw = 1 / c.w;
                for (int q = 0; q < 3; q++) s[k].col[q] = c.col[q] * s[k].iw;
                for (int q = 0; q < 2; q++) s[k].uv[q] = c.uv[q] * s[k].iw;
            }
            for (int f = 1; f + 1 < n; f++) {
                const SV &a = s[0], &b = s[f], &c = s[f + 1];
                const double area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
                if (!(std::fabs(area) > 1e-9) || (area > 0 && !L.twoSided)) continue;
                const int x0 = (std::max)(0, int(std::floor((std::min)({a.x, b.x, c.x})))), x1 = (std::min)(W - 1, int(std::ceil((std::max)({a.x, b.x, c.x}))));
                const int y0 = (std::max)(0, int(std::floor((std::min)({a.y, b.y, c.y})))), y1 = (std::min)(H - 1, int(std::ceil((std::max)({a.y, b.y, c.y}))));
                if (x0 > x1 || y0 > y1) continue;
                const double ia = 1 / area;
                // barycentric weights, linear in x: w1 = ((px - a.x)(c.y - a.y) - (c.x - a.x)(py - a.y)) / area etc.
                const double d1 = (c.y - a.y) * ia, d2 = -(b.y - a.y) * ia, d0 = -d1 - d2;
                for (int y = y0; y <= y1; y++) {
                    const double py = y + 0.5, px0 = x0 + 0.5;
                    double w1 = ((px0 - a.x) * (c.y - a.y) - (c.x - a.x) * (py - a.y)) * ia, w2 = ((b.x - a.x) * (py - a.y) - (px0 - a.x) * (b.y - a.y)) * ia, w0 = 1 - w1 - w2;
                    // the row's span inside the triangle (+ 1 px each side, still tested)
                    int lo = 0, hi = x1 - x0;
                    bool empty = false;
                    auto edge = [&](double wv, double d) {
                        if (d > 1e-12) { const int k = int(std::ceil(-wv / d)) - 1; if (k > lo) lo = k; }
                        else if (d < -1e-12) { const double kk = std::floor(-wv / d) + 1; if (kk < hi) hi = int(kk); }
                        else if (wv < 0) empty = true;
                    };
                    edge(w0, d0); edge(w1, d1); edge(w2, d2);
                    if (empty || lo > hi) continue;
                    w0 += d0 * lo; w1 += d1 * lo; w2 += d2 * lo;
                    for (int x = x0 + lo, xe = x0 + hi; x <= xe; x++, w0 += d0, w1 += d1, w2 += d2) {
                        if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                        const size_t o = size_t(y) * size_t(W) + size_t(x);
                        const float z = float(a.z * w0 + b.z * w1 + c.z * w2);
                        if (dtest && !(z < zbuf[o])) continue;
                        const double iw = a.iw * w0 + b.iw * w1 + c.iw * w2;
                        double r = (a.col[0] * w0 + b.col[0] * w1 + c.col[0] * w2) / iw / 255;
                        double g = (a.col[1] * w0 + b.col[1] * w1 + c.col[1] * w2) / iw / 255;
                        double bl = (a.col[2] * w0 + b.col[2] * w1 + c.col[2] * w2) / iw / 255;
                        double al = 1;
                        if (tex) {
                            const double u = (a.uv[0] * w0 + b.uv[0] * w1 + c.uv[0] * w2) / iw, v = (a.uv[1] * w0 + b.uv[1] * w1 + c.uv[1] * w2) / iw;
                            const long fu = long(std::floor(u * tex->w)), fv = long(std::floor(v * tex->h));
                            const long tx = u >= 0 && u <= 1 ? (std::min)(long(tex->w) - 1, fu) : ((fu % tex->w) + tex->w) % tex->w;
                            const long ty = v >= 0 && v <= 1 ? (std::min)(long(tex->h) - 1, fv) : ((fv % tex->h) + tex->h) % tex->h;
                            if (tx < 0 || ty < 0) continue;
                            const uint8_t* tp = &tex->px[(size_t(ty) * size_t(tex->w) + size_t(tx)) * 4];
                            if (tp[3] < 8) continue;   // (a hole: no colour, no depth)
                            r *= tp[0] / 255.0; g *= tp[1] / 255.0; bl *= tp[2] / 255.0; al = tp[3] / 255.0;
                        }
                        if (dtest && solid) zbuf[o] = z;
                        float* mp = &mbuf[o * 4];
                        mp[0] = float((std::min)(1.0, r) * al); mp[1] = float((std::min)(1.0, g) * al); mp[2] = float((std::min)(1.0, bl) * al); mp[3] = float(al);
                        if (x < bx0) bx0 = x;
                        if (x > bx1) bx1 = x;
                        if (y < by0) by0 = y;
                        if (y > by1) by1 = y;
                    }
                }
            }
        }
        if (bx1 < bx0) return;
        const float ga = float(L.opacityHas ? L.opacity : 1);
        for (int y = by0; y <= by1; y++)
            for (int x = bx0; x <= bx1; x++) {
                const size_t o = size_t(y) * size_t(W) + size_t(x);
                float* mp = &mbuf[o * 4];
                if (mp[3] > 0 || mp[0] > 0 || mp[1] > 0 || mp[2] > 0) {
                    float* d = &cv.c[o * 3];
                    if (L.additive) for (int k = 0; k < 3; k++) d[k] = (std::min)(255.f, d[k] + mp[k] * 255.f * ga);
                    else for (int k = 0; k < 3; k++) d[k] = d[k] * (1 - mp[3] * ga) + mp[k] * 255.f * ga;
                }
                mp[0] = mp[1] = mp[2] = mp[3] = 0;
            }
    }
    static void CutFloor(std::vector<VOut>& verts) {   // csCutFloor: only what is above the floor (world y >= 0)
        std::vector<VOut> out;
        auto lerp = [](const VOut& a, const VOut& b, double f) {
            VOut r;
            for (int i = 0; i < 3; i++) { r.w[i] = a.w[i] + (b.w[i] - a.w[i]) * f; r.col[i] = a.col[i] + (b.col[i] - a.col[i]) * f; }
            for (int i = 0; i < 2; i++) r.uv[i] = a.uv[i] + (b.uv[i] - a.uv[i]) * f;
            return r;
        };
        for (size_t i = 0; i + 2 < verts.size(); i += 3) {
            const VOut t3[3] = {verts[i], verts[i + 1], verts[i + 2]};
            if (t3[0].w[1] >= 0 && t3[1].w[1] >= 0 && t3[2].w[1] >= 0) { out.insert(out.end(), t3, t3 + 3); continue; }
            std::vector<VOut> p;
            for (int c = 0; c < 3; c++) {
                const VOut &a = t3[c], &b = t3[(c + 1) % 3];
                if (a.w[1] >= 0) p.push_back(a);
                if ((a.w[1] >= 0) != (b.w[1] >= 0)) p.push_back(lerp(a, b, a.w[1] / (a.w[1] - b.w[1])));
            }
            for (size_t c = 1; c + 1 < p.size(); c++) { out.push_back(p[0]); out.push_back(p[c]); out.push_back(p[c + 1]); }
        }
        verts.swap(out);
    }

    // ---- the floor (csFloorFar, csDrawFloor, csHazeFloor)
    double FloorFar() {
        if (st.floorFarHas && st.floorFar < 0) return LayerZ(st.floorFar);
        double zFar = -3000;
        for (const Layer& L : st.layers) if (L.depth < 0 && L.visible && GetPic(st, L.image)) zFar = (std::min)(zFar, LayerZ((std::max)(L.depth, -30.0)));
        return zFar;
    }
    void DrawFloor() {
        if (st.floorStyle == "none") return;
        Pic* img = GetPic(st, st.floorImage);
        const double zFar = FloorFar();
        double col[3];
        { static const double d[3] = {0, 0, 0}; Hex(st.floorColor, col, d); }
        Paint p;
        if (img) { p.rgba = img->px.data(); p.w = img->w; p.h = img->h; }
        if (st.floorStyle == "flat") {
            const double z = -2, w = img ? img->w * kUpt : 4096, h = img ? img->h * kUpt : 1400;
            const double halfView = 1400 + 1.2 * (kCamDist - zFar) / cam.p00;
            for (double x0 = -std::ceil(halfView / w) * w; x0 < halfView; x0 += w) {
                double ax, ay, bx, by;
                Proj(x0, 0, z, ax, ay); Proj(x0 + w, -h, z, bx, by);
                if (img) { const double M[6] = {1, 0, 0, 1, 0, 0}; DrawImage(cv, p, 0, 0, img->w, img->h, M, ax, ay, bx - ax + 0.5, by - ay, 1, false); }
                else FillRect(cv, ax, ay, bx - ax + 1, by - ay, col, 1);
            }
            return;
        }
        double xf, yFar;
        Proj(0, 0, zFar, xf, yFar);
        const int top = (std::max)(0, int(std::floor(yFar)));
        if (!img) { FillRect(cv, 0, top, cv.W, cv.H - top, col, 1); return; }
        const double T = st.floorTile > 0 ? st.floorTile : 384;
        for (int r = top; r < cv.H; r += 2) {
            const double ndcy = 1 - (r + 1.0) / cv.H * 2, den = ndcy + cam.m9;
            if (den >= 0) continue;
            const double vz = cam.y * cam.p11 / den, z = vz + kCamDist;
            if (z < zFar) continue;
            const double ppu = cv.W / 2.0 * cam.p00 / -vz;
            const double xl = cam.x - (cv.W / 2.0) / ppu, xr = cam.x + (cv.W / 2.0) / ppu;
            const double ty = (std::min)(double(img->h - 1), std::floor(JsMod(JsMod(z - zFar, T) + T, T) / T * img->h));
            for (double xw = std::floor(xl / T) * T; xw < xr; xw += T) {
                const double dx = (xw - cam.x) * ppu + cv.W / 2.0;
                const double M[6] = {1, 0, 0, 1, 0, 0};
                DrawImage(cv, p, 0, ty, img->w, 1, M, dx, r, T * ppu + 0.5, 2, 1, false);
            }
        }
    }
    void HazeFloor() {
        if (st.floorStyle != "perspective" || !(st.haze.on && st.haze.amount > 0)) return;
        const double zFar = FloorFar();
        double col[3];
        HazeCol(col);
        for (int r = 0; r < cv.H; r += 2) {
            const double ndcy = 1 - (r + 1.0) / cv.H * 2, den = ndcy + cam.m9;
            if (den >= 0) continue;
            const double vz = cam.y * cam.p11 / den, z = vz + kCamDist;
            if (z < zFar) continue;
            const double hf = HazeF(z);
            if (hf < 0.004) continue;
            FillRect(cv, 0, r, cv.W, 2, col, hf);
        }
    }
    void DrawLayer(const Layer& L) { if (L.isModel) DrawModel(L); else DrawPixelLayer(L); }
};

inline int& DebugOnly() { static int v = -1; return v; }   // (test hook: draw only this layer index)
inline double& DebugT() { static double v = -1; return v; }   // (test hook: draw at this time, ms)
inline bool HasPlat(const Stage& st) {
    for (const Layer& L : st.layers) if (L.platform && !L.isModel && L.visible) return true;
    return false;
}

// thumb_floor<n>.png (2026-12-21): the floors above's crack / break / landing triggers as fired long ago, in order (as the editor's
// csFloorThumbs and customstage.cpp PreFireSkipped): their lasting effects (hold -1: layer opacity / tint / brightness / move, sky,
// haze, lights) fully on, the short ones over; a trigger's "anim" / "play" restarted long ago ("once" animations at their end).
// Their "after" chains follow. (csFxNow with every envelope at 1 or 0.)
inline bool NameHit(const std::string& pat, const std::string& nm) {   // csNameHit
    const size_t i = pat.find('*');
    if (i == std::string::npos) return nm == pat;
    const std::string a = pat.substr(0, i), b = pat.substr(i + 1);
    return nm.size() >= pat.size() - 1 && nm.compare(0, a.size(), a) == 0 && nm.compare(nm.size() - b.size(), b.size(), b) == 0;
}
inline std::string HexOf(const double c[3]) {
    char s[8];
    snprintf(s, sizeof s, "#%02x%02x%02x", int((std::max)(0.0, (std::min)(255.0, std::round(c[0])))), int((std::max)(0.0, (std::min)(255.0, std::round(c[1])))),
             int((std::max)(0.0, (std::min)(255.0, std::round(c[2])))));
    return s;
}
inline void ApplyFloorFx(Stage& st, int floors) {
    const J* T = st.root.Get("triggers");
    if (!T || T->t != J::Arr || floors <= 0) return;
    const size_t n = T->a.size();
    std::vector<double> F(n, -1.0);
    auto idx = [&](const std::string& nm) -> int {
        for (size_t i = 0; i < n; i++) if (T->a[i].t == J::Obj && Str(T->a[i].Get("name")) == nm) return int(i);
        return -1;
    };
    double at = 1.0;
    auto mark = [&](const std::string& nm) { const int i = idx(nm); if (i >= 0 && F[size_t(i)] < 0) { F[size_t(i)] = at; at += 1.0; } };
    for (int k = 1; k <= floors; k++) {
        for (int h = 1; h <= 30; h++) mark("Floor crack " + std::to_string(k) + "-" + std::to_string(h));
        mark("Floor break " + std::to_string(k));
        mark("Floor landed " + std::to_string(k + 1));
    }
    for (int pass = 0; pass < 4; pass++)   // "after" chains (csTrigRun)
        for (size_t i = 0; i < n; i++) {
            const J& t = T->a[i];
            if (t.t != J::Obj || Str(t.Get("when")) != "after" || F[i] >= 0) continue;
            const std::string need = Str(t.Get("need"));
            if (!need.empty()) { const int q = idx(need); if (q < 0 || F[size_t(q)] < 0) continue; }
            const int o = idx(Str(t.Get("of")));
            if (o >= 0 && F[size_t(o)] >= 0) F[i] = F[size_t(o)] + Or(t.Get("value"), 0) * 1000.0;
        }
    std::vector<size_t> ord;
    for (size_t i = 0; i < n; i++) if (F[i] >= 0) ord.push_back(i);
    std::stable_sort(ord.begin(), ord.end(), [&](size_t a, size_t b) { return F[a] < F[b]; });
    const double kLongAgo = 6e8;   // (ms: "once" animations at their end)
    struct Rgb { bool set = false; double c[3] = {255, 255, 255}; };
    std::vector<Rgb> rgb(st.layers.size());
    for (size_t i : ord) {
        const J* ef = T->a[i].Get("effects");
        if (!ef || ef->t != J::Arr) continue;
        for (const J& f : ef->a) {
            if (f.t != J::Obj) continue;
            std::string tg = Str(f.Get("target"));
            if (tg.empty()) tg = "layer";
            const bool lasting = Qq(f.Get("hold"), -1) < 0;
            if (tg == "layer") {
                const bool playing = Truthy(f.Get("play")) || Truthy(f.Get("anim"));
                if (!lasting && !playing) continue;
                const std::string pat = Str(f.Get("layer")), anim = Str(f.Get("anim"));
                for (size_t li = 0; li < st.layers.size(); li++) {
                    Layer& L = st.layers[li];
                    if (!NameHit(pat, L.name.empty() ? L.image : L.name)) continue;
                    if (playing) L.tOver = kLongAgo;
                    if (playing && !anim.empty())
                        for (const J* A : L.anims)
                            if (Str(A->Get("name")) == anim) { ReadKeys(A->Get("keys"), L.keys); L.loop = Or(A->Get("loop"), 0); L.once = Truthy(A->Get("once")); break; }
                    if (!lasting) continue;
                    if (const J* o = f.Get("opacity"); o && o->t != J::Null) { L.opacity = JNum(o, 1); L.opacityHas = true; }
                    const J* tn = f.Get("tint"); const J* br = f.Get("bright");
                    if ((tn && Truthy(tn)) || (br && br->t != J::Null)) {
                        Rgb& R = rgb[li];
                        if (!R.set) { HexW(L.tint, R.c); for (double& v : R.c) v *= L.bright; R.set = true; }
                        if (tn && Truthy(tn)) HexW(Str(tn), R.c);
                        if (br && br->t != J::Null) for (double& v : R.c) v *= JNum(br, 1);
                    }
                    const bool posed = L.isModel || !L.keys.empty() || !L.anims.empty();
                    if (posed) continue;   // (keyframed pictures / models: the editor moves them on top of their keys; not drawn here)
                    if (const J* s = f.Get("scale"); s && s->t != J::Null) L.scaleOr *= JNum(s, 1), L.scaleQq *= JNum(s, 1);
                    L.x += Or(f.Get("dx"), 0) * kUpt;
                    L.y += Or(f.Get("dy"), 0) * kUpt;
                }
            } else if (!lasting) continue;
            else if (tg == "haze") {
                st.haze.on = true;
                if (Truthy(f.Get("color"))) st.haze.color = Str(f.Get("color"));
                if (const J* a = f.Get("amount"); a && a->t != J::Null) st.haze.amount = JNum(a, 0);
            } else if (tg == "sky") {
                if (Truthy(f.Get("color"))) st.bg = Str(f.Get("color"));
            } else if (tg == "light") {
                const int li = int(Or(f.Get("light"), 1)) - 1;
                if (li < 0 || li >= int(st.lights.size())) continue;
                Light& l = st.lights[size_t(li)];
                if (Truthy(f.Get("color"))) HexW(Str(f.Get("color")), l.col);
                if (const J* v = f.Get("intensity"); v && v->t != J::Null) { l.off = false; l.intensity = JNum(v, 1); }
                if (const J* v = f.Get("radius"); v && v->t != J::Null) l.radius = JNum(v, 0);
            }
        }
    }
    for (size_t li = 0; li < st.layers.size(); li++)   // colour -> tint, brightness 1 (as csFxNow: coarse steps)
        if (rgb[li].set) {
            double c[3];
            for (int k = 0; k < 3; k++) c[k] = std::round(rgb[li].c[k] / 12) * 12;
            st.layers[li].tint = HexOf(c); st.layers[li].bright = 1;
        }
}
inline bool RenderStageNow(Stage& st, int mode, std::vector<uint8_t>& out, std::string& why);
inline bool RenderStage(Stage& st, int mode, std::vector<uint8_t>& out, std::string& why) {
    if (mode < 3) return RenderStageNow(st, mode, out, why);
    const std::vector<Layer> layers = st.layers;   // (the triggers' changes are for this picture only)
    const std::vector<Light> lights = st.lights;
    const Haze haze = st.haze;
    const std::string bg = st.bg;
    ApplyFloorFx(st, (mode - 3) / 3 + 1);
    const bool ok = RenderStageNow(st, mode, out, why);
    st.layers = layers; st.lights = lights; st.haze = haze; st.bg = bg;
    return ok;
}
inline bool RenderStageNow(Stage& st, int mode, std::vector<uint8_t>& out, std::string& why) {
    st.fbPrev = mode >= 3 ? (mode - 3) / 3 + 1 : 0;   // (thumb_floor<n>[_plat|_noplat].png: modes 3 (n - 1) + 0 / 1 / 2, the stage after n - 1 breaks)
    Frame fr(st);
    // the camera (csDraw stageOnly): the chosen thumbnail view, else Hero Clash's widest view at the centre
    {
        const bool clash = st.hasThumbCam ? st.tcClash : true;
        if (clash) {
            const double m = st.maxWidth, zoom = m >= 640 && m < 640 * 3 ? m / 640 : 3;   // csHcZMax
            const double shift = -0.46 - (-0.00417 * 160 - 0.411) / zoom;
            fr.cam = {2.539 / zoom, 3.385 / zoom, 0.41 / zoom - shift, 160, 0, zoom};
        } else fr.cam = {2.539, 3.385, 0.41, 95, st.hasThumbCam ? st.tcX : 0, 1};
        if (st.tcCamHas) {
            const J* c = st.tcCam;
            for (const auto& kv : c->o) {
                if (kv.second.t != J::Num) continue;
                if (kv.first == "p00") fr.cam.p00 = kv.second.n;
                else if (kv.first == "p11") fr.cam.p11 = kv.second.n;
                else if (kv.first == "m9") fr.cam.m9 = kv.second.n;
                else if (kv.first == "y") fr.cam.y = kv.second.n;
                else if (kv.first == "x") fr.cam.x = kv.second.n;
                else if (kv.first == "zoom") fr.cam.zoom = kv.second.n;
            }
        }
    }
    // the moment: the stage's chosen one (thumbCam.t), else ~0.8 s in - the editor makes the picture right after the stage loads,
    // so its clock has run 0.25 .. 1.3 s (measured on the 2026-12-19 thumbnails); t = 0 would show the arcade stages' first
    // one-frame (17 ms) cells, which are start-up garbage
    fr.t = st.tcTHas ? st.tcT : kDefaultT;
    if (DebugT() >= 0) fr.t = DebugT();
    fr.zoomForGrow = 1;   // (csModelVerts reads csCam().zoom of the editor's own view: the Regular view's 1)
    Canvas& cv = fr.cv;
    cv.c.assign(size_t(cv.W) * size_t(cv.H) * 3, 0.f);
    fr.zbuf.assign(size_t(cv.W) * size_t(cv.H), INFINITY);
    {
        double bg[3];
        static const double white[3] = {255, 255, 255};
        Hex(st.bg, bg, white);
        for (size_t i = 0; i < cv.c.size(); i += 3) { cv.c[i] = float(bg[0]); cv.c[i + 1] = float(bg[1]); cv.c[i + 2] = float(bg[2]); }
    }
    const bool noPlat = !st.platAlways && (mode < 3 ? mode == 2 : (mode - 3) % 3 == 2);
    auto fxL = [&](const Layer& L) {
        if (DebugOnly() >= 0 && L.idx != DebugOnly()) return;
        if (noPlat && L.platform) return;
        if (L.opacityHas && L.opacity == 0) return;   // (a trigger's layer waiting)
        fr.DrawLayer(L);
    };
    auto order = [](std::vector<const Layer*> v) {
        std::stable_sort(v.begin(), v.end(), [](const Layer* a, const Layer* b) {
            const double da = std::isnan(a->depth) ? 0 : a->depth, db = std::isnan(b->depth) ? 0 : b->depth;
            return da < db || (da == db && a->idx < b->idx);
        });
        return v;
    };
    // csBackOrder
    std::vector<const Layer*> back, floors, plain, pre, post, over, front;
    for (const Layer& L : st.layers) if (L.depth < 0 || L.behind) back.push_back(&L);
    for (const Layer* L : back) if (L->floor) floors.push_back(L);
    double edge = 0;
    for (const Layer* L : back) if (!L->floor) edge = (std::min)(edge, L->depth);
    if (st.floorFarHas && st.floorFar < 0) edge = st.floorFar;
    for (const Layer* L : back) if (!L->floor && !L->overFloor) plain.push_back(L);
    if (!floors.empty()) { for (const Layer* L : plain) if (L->underFloor || L->depth <= edge) pre.push_back(L); }
    else pre = plain;
    if (!floors.empty()) for (const Layer* L : plain) if (!L->underFloor && L->depth > edge) post.push_back(L);
    for (const Layer* L : back) if (L->overFloor && !L->floor) over.push_back(L);
    for (const Layer& L : st.layers) if (L.depth >= 0 && !L.behind) front.push_back(&L);
    for (const Layer* L : order(pre)) fxL(*L);
    fr.DrawFloor();
    fr.HazeFloor();
    for (const Layer* L : order(floors)) fxL(*L);
    for (const Layer* L : order(post)) fxL(*L);
    for (const Layer* L : order(over)) fxL(*L);
    // (csFlash: no trigger has fired)
    for (const Layer* L : order(front)) fxL(*L);
    // the top 3/4 (512 x 288), halved to 256 x 144
    out.assign(256 * 144 * 4, 255);
    for (int y = 0; y < 144; y++)
        for (int x = 0; x < 256; x++) {
            for (int k = 0; k < 3; k++) {
                const float* c0 = &cv.c[(size_t(y * 2) * size_t(cv.W) + size_t(x * 2)) * 3 + size_t(k)];
                const float s = c0[0] + c0[3] + c0[size_t(cv.W) * 3] + c0[size_t(cv.W) * 3 + 3];
                out[(size_t(y) * 256 + size_t(x)) * 4 + size_t(k)] = uint8_t((std::max)(0, (std::min)(255, int(std::lround(s / 4)))));
            }
        }
    (void)why;
    return true;
}

// The last stage drawn stays loaded (its three pictures come one after another).
inline std::unique_ptr<Stage>& Cached() { static std::unique_ptr<Stage> s; return s; }
inline Stage* Load(const std::wstring& dir, std::string& why) {
    auto& c = Cached();
    if (c && c->dir == dir) return c.get();
    c.reset();
    auto st = std::make_unique<Stage>();
    if (!LoadStage(dir, *st, why)) return nullptr;
    c = std::move(st);
    return c.get();
}
}  // namespace detail

// mode 0 = thumb.png, 1 = thumb_plat.png, 2 = thumb_noplat.png, 3 (n - 1) + 0 / 1 / 2 = thumb_floor<n>.png / thumb_floor<n>_plat.png / thumb_floor<n>_noplat.png (n = 2 .. FloorPictures + 1). out = 256*144*4 RGBA8 (straight alpha, opaque), top row first.
inline bool Render(const std::wstring& stageDir, int mode, std::vector<uint8_t>& out, std::string& why) {
    detail::Stage* st = detail::Load(stageDir, why);
    if (!st) return false;
    return detail::RenderStage(*st, mode, out, why);
}
// whether modes 1 and 2 apply (as csThumbNow decides: a visible picture layer marked "platform")
inline bool HasPlatforms(const std::wstring& stageDir) {
    std::string why;
    detail::Stage* st = detail::Load(stageDir, why);
    return st && detail::HasPlat(*st);
}
// thumb_floor<n>.png (2026-12-21, the stage selector's floor panel; as csFloorThumbs): how many lower floors get a picture - a floor-break
// stage's breaks; 0 for a playlist stage
inline int FloorPictures(const std::wstring& stageDir) {
    std::string why;
    detail::Stage* st = detail::Load(stageDir, why);
    return st && st->fbOn && !st->cycle ? st->fbBreaks : 0;
}
// frees the last stage's pictures and models
inline void ClearCache() { detail::Cached().reset(); }
}  // namespace thumbrender
