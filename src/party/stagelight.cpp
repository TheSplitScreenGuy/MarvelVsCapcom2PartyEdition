#include "stagelight.h"
#include "stagecfg.h"

#include <windows.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace stagelight {
namespace {

void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char b[512];
    va_list a;
    va_start(a, fmt);
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, a);
    va_end(a);
    g_log(b);
}

constexpr int kStages = 17;   // stage ids 0x00..0x10

// ---- built-in defaults ------------------------------------------------------------------------------------
Light L(int type, float x, float y, float depth, float radius, uint32_t rgb, float intensity, int anim = kSteady,
        float speed = 1.f, float phase = 0.f) {
    Light l;
    l.type = type; l.x = x; l.y = y; l.depth = depth; l.radius = radius;
    l.r = ((rgb >> 16) & 255) / 255.f; l.g = ((rgb >> 8) & 255) / 255.f; l.b = (rgb & 255) / 255.f;
    l.intensity = intensity; l.anim = anim; l.speed = speed; l.phase = phase;
    return l;
}
Light Floor(float x0, float x1, uint32_t rgb, float intensity, int anim = kSteady, float speed = 1.f) {
    Light l = L(kFloor, 0, 0, 0, 0, rgb, intensity, anim, speed);
    l.x0 = x0; l.x1 = x1;
    return l;
}

volatile LONG g_bold = 1;   // rim glow style (shaderfx::SetRimStyle): 1 bold, 0 classic

std::vector<Light> Defaults(int stage) {
    std::vector<Light> v;
    switch (stage) {
    case 0x0E:   // CAVE (LAVA): the lava below, flickering. Bold: the brighter orange the TheSplitScreenGuy picked (2026-11-25);
                 // classic: the first rim's (1, 0.42, 0.10) x 1.2 (the look from 2026-11-24)
        // (the lava's own rim style, or the global one)
        if (stagecfg::RimStyle(0x0E) != 0) v.push_back(Floor(-2000.f, 2000.f, 0xFF7A29, 1.25f, kFlicker));
        else v.push_back(Floor(-2000.f, 2000.f, 0xFF6B1A, 1.2f, kFlicker));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xFFF0E6, 0.7f));
        break;
    case 0x00:   // AIRSHIP (day, overcast, high up): cool sky light from above / behind, warm bounce off the deck
        v.push_back(L(kKey, -0.45f, -1.f, -0.3f, 0.f, 0xDDE4EE, 0.5f));
        v.push_back(Floor(-2000.f, 2000.f, 0xE0B070, 0.4f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xC8D0DC, 0.8f));
        break;
    case 0x01:   // DESERT (SUNSET): the low sun behind the rock arch at the centre (Hero Clash full view, cell_03):
                 // strong orange from behind (rims), warm bounce off the sand, purple shadows
        v.push_back(L(kKey, -0.1f, -0.15f, -0.9f, 0.f, 0xFF8A3A, 1.0f));
        v.push_back(Floor(-2500.f, 2500.f, 0xE07448, 0.3f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xB394C8, 0.7f));
        break;
    case 0x0A:   // DESERT (DAY): high warm-white sun, pale sand bounce, sky-blue shadows
        v.push_back(L(kKey, 0.35f, -1.f, 0.1f, 0.f, 0xFFF2D8, 0.6f));
        v.push_back(Floor(-2500.f, 2500.f, 0xE6C08A, 0.45f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xBFD4FF, 0.8f));
        break;
    case 0x09:   // AIRSHIP (NIGHT): moonlight from the upper left, the cyan engine light at the centre machine,
                 // red / green navigation lights blinking on it (Hero Clash full view, dumps\stageview\cell_02)
        v.push_back(L(kKey, -0.6f, -0.9f, -0.4f, 0.f, 0x9FB8FF, 0.45f));   // 0.55 -> 0.45: darker night (TheSplitScreenGuy 2026-12-06)
        v.push_back(L(kPoint, 65.f, 130.f, -0.6f, 450.f, 0x40E0FF, 1.0f, kPulse, 0.6f, 0.f));
        v.push_back(L(kPoint, 45.f, 160.f, -0.5f, 200.f, 0xFF3030, 0.9f, kBlink, 0.7f, 0.f));
        v.push_back(L(kPoint, 85.f, 160.f, -0.5f, 200.f, 0x30FF60, 0.9f, kBlink, 0.7f, 3.14f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0x9AAEE0, 0.58f));             // 0.7 -> 0.58
        break;
    case 0x05:   // CAVE: the glowing turquoise stream behind the fighters (x from the Hero Clash full view,
                 // dumps\stageview\cell_10), a dim cool light from the cave roof, a faint blue from the skull tunnel
        v.push_back(Floor(-650.f, 800.f, 0x3FE0D8, 0.9f, kShimmer, 0.8f));
        v.push_back(L(kKey, 0.25f, -1.f, 0.f, 0.f, 0xBFE8D0, 0.35f));
        v.push_back(L(kPoint, 150.f, 110.f, -0.8f, 550.f, 0x5A78FF, 0.6f, kPulse, 0.4f, 0.f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xB8D8D0, 0.72f));
        break;
    case 0x08:   // FINAL STAGE (positions from the Hero Clash full view, dumps\stageview\cell_16; heights checked
                 // against the projected camera: the feet are at 0, the outer spheres ~190, inner / braziers ~145).
                 // The spheres cycle their own colours, so they light pale blue-white.
        v.push_back(L(kPoint, -630.f, 190.f, -0.5f, 700.f, 0xC8E6FF, 1.4f, kPulse, 0.9f, 0.0f));    // outer spheres
        v.push_back(L(kPoint, 630.f, 190.f, -0.5f, 700.f, 0xC8E6FF, 1.4f, kPulse, 0.9f, 1.7f));
        v.push_back(L(kPoint, -205.f, 145.f, -0.4f, 560.f, 0xC8E6FF, 1.3f, kPulse, 1.3f, 0.6f));    // inner spheres
        v.push_back(L(kPoint, 205.f, 145.f, -0.4f, 560.f, 0xC8E6FF, 1.3f, kPulse, 1.3f, 2.3f));
        // braziers: at the flames (215; 150 put their halos on the table below, 2026-11-25)
        v.push_back(L(kPoint, -337.f, 215.f, -0.2f, 400.f, 0xFF8C26, 1.0f, kFlicker, 1.f, 0.3f));
        v.push_back(L(kPoint, 337.f, 215.f, -0.2f, 400.f, 0xFF8C26, 1.0f, kFlicker, 1.f, 1.1f));
        v.push_back(Floor(-1300.f, -330.f, 0x4DFF59, 0.9f, kShimmer, 0.6f));                        // green pools
        v.push_back(Floor(270.f, 1300.f, 0x4DFF59, 0.9f, kShimmer, 0.6f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xBFD1FF, 0.7f));                                       // dark blue hall
        // (the ceiling disc is left out: 8 lights besides the ambient)
        break;
    // ---- the remaining stages (2026-11-26; from the Hero Clash full views, dumps\stageview\cell_NN: at the 3x view
    // 1 px of the 1540 px picture ~ 1.25 stage units across, ~1.8 up from the feet) ----
    case 0x02:   // FACTORY: dark hall; the red warning light on the crane arm at the left, a cold white lamp
                 // behind the right machine, a dim steel-blue light from the roof
        v.push_back(L(kPoint, -470.f, 380.f, -0.6f, 650.f, 0xFF2A1A, 1.1f, kPulse, 0.8f, 0.f));
        v.push_back(L(kPoint, 330.f, 300.f, -0.8f, 550.f, 0xCFE4FF, 0.8f, kFlicker, 0.6f, 0.f));
        v.push_back(L(kKey, 0.2f, -1.f, -0.2f, 0.f, 0x9FB4D0, 0.35f));
        v.push_back(Floor(-2000.f, 2000.f, 0x8090A8, 0.25f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xA8B0C0, 0.72f));
        break;
    case 0x03:   // CARNIVAL (night): the Ferris wheel's magenta hub lights at the right, the carousel's warm bulbs
                 // further right, the yellow search light at the left, warm lamplit ground, purple sky
        v.push_back(L(kPoint, 310.f, 330.f, -0.8f, 650.f, 0xFF4FD0, 1.1f, kPulse, 1.2f, 0.f));
        v.push_back(L(kPoint, 680.f, 160.f, -0.4f, 500.f, 0xFFA040, 1.0f, kFlicker, 1.5f, 0.7f));
        v.push_back(L(kPoint, -560.f, 520.f, -0.8f, 600.f, 0xFFE070, 0.8f, kPulse, 0.35f, 1.3f));
        v.push_back(Floor(-2000.f, 2000.f, 0xFFB060, 0.35f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xC8A8E0, 0.75f));
        break;
    case 0x0C:   // CARNIVAL (DUSK): the same lights, the sky still lit: pinker, softer bulbs
        v.push_back(L(kPoint, 310.f, 330.f, -0.8f, 650.f, 0xFF60C0, 0.9f, kPulse, 1.2f, 0.f));
        v.push_back(L(kPoint, 680.f, 160.f, -0.4f, 500.f, 0xFFB070, 0.8f, kFlicker, 1.5f, 0.7f));
        v.push_back(L(kKey, -0.3f, -0.4f, -0.8f, 0.f, 0xFF9AB8, 0.5f));
        v.push_back(Floor(-2000.f, 2000.f, 0xE0A070, 0.3f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xD0A8D8, 0.78f));
        break;
    case 0x04:   // SWAMP: pale green-grey mist, soft light from the bright haze behind, the murky water's bounce
        v.push_back(L(kKey, 0.2f, -0.5f, -0.85f, 0.f, 0xE4F0D8, 0.55f));
        v.push_back(Floor(-2000.f, 2000.f, 0x8FB080, 0.3f, kShimmer, 0.5f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xB8C8B0, 0.78f));
        break;
    case 0x0D:   // SWAMP (EVENING): the pink evening haze behind (rims), lavender shade, pale water bounce
        v.push_back(L(kKey, -0.25f, -0.35f, -0.9f, 0.f, 0xFFB0C8, 0.7f));
        v.push_back(Floor(-2000.f, 2000.f, 0xE0B8C8, 0.3f, kShimmer, 0.5f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xC8B0D0, 0.78f));
        break;
    case 0x06:   // CLOCK TOWER: clear day, sun high at the upper right, light off the pale paving, blue sky shade
        v.push_back(L(kKey, 0.5f, -1.f, -0.2f, 0.f, 0xFFF0D8, 0.6f));
        v.push_back(Floor(-2000.f, 2000.f, 0xD8C8A8, 0.35f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xBCD0F0, 0.8f));
        break;
    case 0x0F:   // CLOCK TOWER (SNOW): overcast, falling snow: cool soft light from above, bright snow bounce
        v.push_back(L(kKey, 0.1f, -1.f, -0.3f, 0.f, 0xD8E4F4, 0.45f));
        v.push_back(Floor(-2000.f, 2000.f, 0xE8F0FF, 0.5f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xB4BED0, 0.78f));
        break;
    case 0x07:   // GLACIER: polar night, the aurora's violet / green behind, ice bounce from below
        v.push_back(L(kPoint, 180.f, 520.f, -0.9f, 900.f, 0xB070FF, 0.9f, kPulse, 0.25f, 0.f));
        v.push_back(L(kPoint, 420.f, 480.f, -0.9f, 700.f, 0x60FFB0, 0.6f, kPulse, 0.2f, 2.f));
        v.push_back(Floor(-2000.f, 2000.f, 0xC8E0FF, 0.45f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xA8B4D8, 0.75f));
        break;
    case 0x10:   // RIVER RAFT: hazy daylight down the canyon, the river glinting below (shimmer)
        v.push_back(L(kKey, -0.3f, -0.8f, -0.5f, 0.f, 0xFFF4E0, 0.5f));
        v.push_back(Floor(-2000.f, 2000.f, 0x90C0E0, 0.35f, kShimmer, 0.9f));
        v.push_back(L(kAmbient, 0, 0, 0, 0, 0xC0CCE0, 0.8f));
        break;
    default:
        break;
    }
    return v;
}

// ---- the player's stages (party_lights.json) ------------------------------------------------------------------
SRWLOCK g_lock = SRWLOCK_INIT;
std::wstring g_path;
bool g_custom[kStages] = {};
std::vector<Light> g_user[kStages];

// Minimal JSON reader (as presets.cpp)
struct J {
    enum T { Null, Num, Str, Arr, Obj } t = Null;
    double n = 0;
    std::string s;
    std::vector<J> a;
    std::vector<std::pair<std::string, J>> o;
    const J* Get(const char* k) const {
        for (const auto& e : o) if (e.first == k) return &e.second;
        return nullptr;
    }
};
struct Parser {
    const char* p;
    const char* end;
    void Ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++; }
    bool Lit(const char* w) {
        size_t n = strlen(w);
        if (size_t(end - p) >= n && !memcmp(p, w, n)) { p += n; return true; }
        return false;
    }
    bool Str(std::string& out) {
        if (p >= end || *p != '"') return false;
        p++;
        while (p < end && *p != '"') {
            char c = *p++;
            if (c == '\\' && p < end) { char e = *p++; out += e == 'n' ? '\n' : e == 't' ? '\t' : e; continue; }
            out += c;
        }
        if (p >= end) return false;
        p++;
        return true;
    }
    bool Val(J& v, int depth) {
        if (depth > 12) return false;
        Ws();
        if (p >= end) return false;
        if (*p == '{') {
            v.t = J::Obj; p++; Ws();
            if (p < end && *p == '}') { p++; return true; }
            for (;;) {
                Ws();
                std::string k;
                if (!Str(k)) return false;
                Ws();
                if (p >= end || *p != ':') return false;
                p++;
                J c;
                if (!Val(c, depth + 1)) return false;
                v.o.emplace_back(std::move(k), std::move(c));
                Ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == '}') { p++; return true; }
                return false;
            }
        }
        if (*p == '[') {
            v.t = J::Arr; p++; Ws();
            if (p < end && *p == ']') { p++; return true; }
            for (;;) {
                J c;
                if (!Val(c, depth + 1)) return false;
                v.a.push_back(std::move(c));
                Ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == ']') { p++; return true; }
                return false;
            }
        }
        if (*p == '"') { v.t = J::Str; return Str(v.s); }
        if (Lit("true")) { v.t = J::Num; v.n = 1; return true; }
        if (Lit("false")) { v.t = J::Num; v.n = 0; return true; }
        if (Lit("null")) { v.t = J::Null; return true; }
        char* e = nullptr;
        std::string num(p, size_t((std::min)(end - p, ptrdiff_t(32))));
        double d = strtod(num.c_str(), &e);
        if (e == num.c_str()) return false;
        p += e - num.c_str();
        v.t = J::Num; v.n = d;
        return true;
    }
};
float Num(const J* v, float def) { return v && v->t == J::Num && std::isfinite(v->n) ? float(v->n) : def; }
std::string Text(const J* v) { return v && v->t == J::Str ? v->s : std::string(); }

const char* kTypeNames[] = {"key", "point", "floor", "ambient"};
const char* kAnimNames[] = {"steady", "pulse", "flicker", "blink", "shimmer", "sweep"};
int Index(const std::string& s, const char* const* names, int n, int def) {
    for (int i = 0; i < n; i++) if (s == names[i]) return i;
    return def;
}
float Clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

bool LightFrom(const J& o, Light& l) {
    if (o.t != J::Obj) return false;
    l.type = Index(Text(o.Get("type")), kTypeNames, 4, -1);
    if (l.type < 0) return false;
    l.x = Clamp(Num(o.Get("x"), 0.f), -5000.f, 5000.f);
    l.y = Clamp(Num(o.Get("y"), 0.f), -5000.f, 5000.f);
    l.depth = Clamp(Num(o.Get("depth"), 0.f), -1.f, 1.f);
    l.radius = Clamp(Num(o.Get("radius"), 600.f), 10.f, 10000.f);
    l.x0 = Clamp(Num(o.Get("x0"), -2000.f), -5000.f, 5000.f);
    l.x1 = Clamp(Num(o.Get("x1"), 2000.f), -5000.f, 5000.f);
    std::string c = Text(o.Get("color"));
    unsigned rgb = 0xFFFFFF;
    if (c.size() == 7 && c[0] == '#') rgb = unsigned(strtoul(c.c_str() + 1, nullptr, 16));
    l.r = ((rgb >> 16) & 255) / 255.f; l.g = ((rgb >> 8) & 255) / 255.f; l.b = (rgb & 255) / 255.f;
    l.intensity = Clamp(Num(o.Get("intensity"), 1.f), 0.f, 4.f);
    l.anim = Index(Text(o.Get("anim")), kAnimNames, 6, kSteady);
    l.speed = Clamp(Num(o.Get("speed"), 1.f), 0.f, 10.f);
    l.phase = Clamp(Num(o.Get("phase"), 0.f), -100.f, 100.f);
    l.swing = Clamp(Num(o.Get("swing"), 0.f), 0.f, 3000.f);
    const J* off = o.Get("off");
    l.off = off && off->t == J::Num && off->n != 0;   // (true parses as 1)
    return true;
}
void Append(std::string& o, const Light& l) {
    char b[512];
    unsigned rgb = (unsigned(Clamp(l.r, 0, 1) * 255.f + .5f) << 16) | (unsigned(Clamp(l.g, 0, 1) * 255.f + .5f) << 8) |
                   unsigned(Clamp(l.b, 0, 1) * 255.f + .5f);
    _snprintf_s(b, _TRUNCATE,
                "{\"type\":\"%s\",\"x\":%.1f,\"y\":%.1f,\"depth\":%.2f,\"radius\":%.0f,\"x0\":%.0f,\"x1\":%.0f,"
                "\"color\":\"#%06X\",\"intensity\":%.2f,\"anim\":\"%s\",\"speed\":%.2f,\"phase\":%.2f,\"swing\":%.0f%s}",
                kTypeNames[l.type], l.x, l.y, l.depth, l.radius, l.x0, l.x1, rgb, l.intensity, kAnimNames[l.anim],
                l.speed, l.phase, l.swing, l.off ? ",\"off\":true" : "");
    o += b;
}

// Parses {"stages":{"08":[...]}} into per-stage lists. custom[i] = stage i present.
bool Decode(const std::string& text, std::vector<Light> out[kStages], bool custom[kStages], std::string* err) {
    J root;
    Parser ps{text.data(), text.data() + text.size()};
    if (!ps.Val(root, 0) || root.t != J::Obj) { if (err) *err = "not valid JSON"; return false; }
    const J* st = root.Get("stages");
    if (!st || st->t != J::Obj) { if (err) *err = "no \"stages\" object"; return false; }
    for (int i = 0; i < kStages; i++) { out[i].clear(); custom[i] = false; }
    for (const auto& e : st->o) {
        int id = int(strtol(e.first.c_str(), nullptr, 16));
        if (id < 0 || id >= kStages || e.second.t != J::Arr) continue;
        custom[id] = true;
        for (const J& lj : e.second.a) {
            Light l;
            if (LightFrom(lj, l) && out[id].size() < size_t(kMaxLights + 1)) out[id].push_back(l);   // + ambient
        }
    }
    return true;
}

std::string ReadText(const std::wstring& path) {
    std::string s;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
    fclose(f);
    return s;
}

void Load() {
    std::string text = ReadText(g_path);
    std::vector<Light> lists[kStages];
    bool custom[kStages] = {};
    std::string err;
    if (!text.empty() && !Decode(text, lists, custom, &err)) {
        Logf("stagelight: %ls: %s - defaults used", g_path.c_str(), err.c_str());
        return;
    }
    AcquireSRWLockExclusive(&g_lock);
    for (int i = 0; i < kStages; i++) { g_user[i] = lists[i]; g_custom[i] = custom[i]; }
    ReleaseSRWLockExclusive(&g_lock);
    int n = 0;
    for (bool c : custom) n += c;
    Logf("stagelight: %d stage(s) from %ls", n, g_path.c_str());
}

// ---- frame camera (draw thread) ----------------------------------------------------------------------------
float g_cam[32];
bool g_haveCam = false;
int g_frameStage = -1;
bool FlatProj(const float* d) { return d[0] > 0.99f && d[0] < 1.01f && fabsf(d[9]) < 1e-3f; }

}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }
void SetFile(const std::wstring& path) {
    g_path = path;
    Load();
}

namespace {
int g_ovStage = -1;               // a custom stage stands in for this stage (g_lock)
std::vector<Light> g_ovLights;    // ... with these lights
}  // namespace
void SetOverride(int stage, const std::vector<Light>& lights) {
    AcquireSRWLockExclusive(&g_lock);
    g_ovStage = stage;
    g_ovLights = stage >= 0 ? lights : std::vector<Light>();
    ReleaseSRWLockExclusive(&g_lock);
}
void SetOverridePos(int stage, int i, float x, float y) {
    AcquireSRWLockExclusive(&g_lock);
    if (stage == g_ovStage && i >= 0 && i < int(g_ovLights.size())) { g_ovLights[size_t(i)].x = x; g_ovLights[size_t(i)].y = y; }
    ReleaseSRWLockExclusive(&g_lock);
}
bool ParseLights(const std::string& stageJson, std::vector<Light>* out) {
    out->clear();
    J root;
    Parser ps{stageJson.data(), stageJson.data() + stageJson.size()};
    if (!ps.Val(root, 0) || root.t != J::Obj) return false;
    const J* ls = root.Get("lights");
    if (!ls || ls->t != J::Arr) return true;
    for (const J& lj : ls->a) {
        Light l;
        if (LightFrom(lj, l) && out->size() < size_t(kMaxLights + 1)) out->push_back(l);
    }
    return true;
}

volatile float g_finalGone = 0.f, g_finalRed = 0.f;
void SetFinalLook(float gone, float red) { g_finalGone = gone; g_finalRed = red; }
float FinalRed() { return g_finalRed; }
std::vector<Light> Get(int stage) {
    if (stage < 0 || stage >= kStages) return {};
    AcquireSRWLockShared(&g_lock);
    std::vector<Light> v = stage == g_ovStage ? g_ovLights : g_custom[stage] ? g_user[stage] : Defaults(stage);
    ReleaseSRWLockShared(&g_lock);
    for (Light& l : v) if (l.off) l.intensity = 0.f;   // switched off in the editor: kept (same order), shining nothing
    const float gone = g_finalGone, red = g_finalRed;
    if (stage == 0x08 && stage != g_ovStage && (gone > 0.f || red > 0.f))
        for (Light& l : v) {
            if (l.type == kPoint) { l.fade = 1.f - gone; l.intensity *= l.fade; }
            else if (l.type == kFloor || l.type == kAmbient) {
                const float to[3] = {l.type == kFloor ? 1.f : 0.85f, l.type == kFloor ? 0.17f : 0.6f, l.type == kFloor ? 0.08f : 0.58f};
                l.r += (to[0] - l.r) * red; l.g += (to[1] - l.g) * red; l.b += (to[2] - l.b) * red;
            }
        }
    return v;
}
bool HasLights(int stage) { return !Get(stage).empty(); }
void SetBold(bool on) { InterlockedExchange(&g_bold, on ? 1 : 0); }

std::string ReadJson() {
    std::string o = "{\"version\":1,\"stages\":{";
    for (int i = 0; i < kStages; i++) {
        char k[16];
        _snprintf_s(k, _TRUNCATE, "%s\"%02X\":[", i ? "," : "", i);
        o += k;
        AcquireSRWLockShared(&g_lock);
        std::vector<Light> v = g_custom[i] ? g_user[i] : Defaults(i);   // (not a custom stage's override)
        ReleaseSRWLockShared(&g_lock);
        for (size_t j = 0; j < v.size(); j++) { if (j) o += ","; Append(o, v[j]); }
        o += "]";
    }
    o += "},\"custom\":[";
    AcquireSRWLockShared(&g_lock);
    bool first = true;
    for (int i = 0; i < kStages; i++)
        if (g_custom[i]) { char k[8]; _snprintf_s(k, _TRUNCATE, "%s\"%02X\"", first ? "" : ",", i); o += k; first = false; }
    ReleaseSRWLockShared(&g_lock);
    o += "]}";
    return o;
}

bool WriteJson(const std::string& json, std::string* err) {
    std::vector<Light> lists[kStages];
    bool custom[kStages] = {};
    if (!Decode(json, lists, custom, err)) return false;
    // write the normalised document (only the player's stages)
    std::string o = "{\"version\":1,\"stages\":{";
    bool first = true;
    for (int i = 0; i < kStages; i++) {
        if (!custom[i]) continue;
        char k[16];
        _snprintf_s(k, _TRUNCATE, "%s\"%02X\":[", first ? "" : ",", i);
        o += k;
        first = false;
        for (size_t j = 0; j < lists[i].size(); j++) { if (j) o += ","; Append(o, lists[i][j]); }
        o += "]";
    }
    o += "}}";
    FILE* f = nullptr;
    if (_wfopen_s(&f, g_path.c_str(), L"wb") != 0 || !f) { if (err) *err = "party_lights.json could not be written"; return false; }
    fwrite(o.data(), 1, o.size(), f);
    fclose(f);
    AcquireSRWLockExclusive(&g_lock);
    for (int i = 0; i < kStages; i++) { g_user[i] = lists[i]; g_custom[i] = custom[i]; }
    ReleaseSRWLockExclusive(&g_lock);
    Logf("stagelight: saved (%zu bytes)", o.size());
    return true;
}

void Frame(const uint8_t* buf, int bytes, int count, int stage) {
    g_haveCam = false;
    g_frameStage = stage;
    if (!buf) return;
    __try {
        uint32_t p = 0;
        for (int i = 0; i < count; i++) {
            if (p + 0x18 > uint32_t(bytes)) return;
            auto* h = reinterpret_cast<const uint32_t*>(buf + p);
            if (p + 0x18 + h[1] > uint32_t(bytes)) return;
            if (h[0] == 4 && h[1] == 0x80) {
                auto* d = reinterpret_cast<const float*>(buf + p + 0x18);
                if (!FlatProj(d)) {   // the first 3D projection = the stage camera
                    memcpy(g_cam, d, sizeof(g_cam));
                    g_haveCam = true;
                    return;
                }
            }
            p += 0x18 + h[1];
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_haveCam = false;
    }
}

bool Project(float x, float y, float z, float* nx, float* ny) {
    return g_haveCam && ProjectWith(g_cam, x, y, z, nx, ny);
}
bool ProjectWith(const float cam[32], float x, float y, float z, float* nx, float* ny) {
    const float* P = cam;
    const float* V = cam + 16;
    float v[4] = {x, y, z, 1.f}, e[4], c[4];
    for (int j = 0; j < 4; j++) e[j] = v[0] * V[j] + v[1] * V[4 + j] + v[2] * V[8 + j] + v[3] * V[12 + j];
    for (int j = 0; j < 4; j++) c[j] = e[0] * P[j] + e[1] * P[4 + j] + e[2] * P[8 + j] + e[3] * P[12 + j];
    if (!(fabsf(c[3]) > 1e-6f)) return false;
    *nx = c[0] / c[3];
    *ny = c[1] / c[3];
    return std::isfinite(*nx) && std::isfinite(*ny);
}
int FrameStage() { return g_haveCam ? g_frameStage : -1; }
bool Camera(float out[32]) {
    if (!g_haveCam) return false;
    memcpy(out, g_cam, sizeof(g_cam));
    return true;
}

}  // namespace stagelight
