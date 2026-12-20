#include "stagecfg.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "atmos.h"
#include "shaderfx.h"

namespace stagecfg {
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

const char* const kNames[kKeys] = {"fx", "fxStrength", "light", "lightStrength", "fighterLight", "rimStyle",
                                   "normalSmooth", "shade", "reflect", "auroraSize"};
const int kMin[kKeys] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
const int kMax[kKeys] = {1, 200, 1, 200, 2, 1, 100, 60, 200, 200};

std::wstring g_ini;
volatile LONG g_val[kStages][kKeys];   // -1 = not set
bool g_init = false;

void Init() {
    if (g_init) return;
    for (auto& s : g_val) for (auto& v : s) v = -1;
    g_init = true;
}

int Defaults(int stage, Key k) {   // built-in per-stage defaults of the per-stage-only settings
    // desert sunset 12 -> 45 (TheSplitScreenGuy: backlit, darker; "try 45% darker"); glacier 35 (TheSplitScreenGuy 2026-11-26: "a little dark
    // for the characters")
    if (k == kShade) return stage == 0x05 ? 36 : stage == 0x09 ? 22 : stage == 0x01 ? 45 : stage == 0x07 ? 35 : 0;
    if (k == kReflect) return stage == 0x05 ? 100 : 0;
    if (k == kAuroraSize) return stage == 0x07 ? 100 : 0;   // (TheSplitScreenGuy 2026-12-04: the aurora scaling as a slider)
    return -1;
}

int KeyOf(const char* name) {
    for (int k = 0; k < kKeys; k++) if (!strcmp(kNames[k], name)) return k;
    return -1;
}

}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }

void Load(const std::wstring& ini) {
    Init();
    g_ini = ini;
    int n = 0;
    for (int s = 0; s < kStages; s++) {
        wchar_t sec[16];
        swprintf_s(sec, L"stage%02X", s);
        for (int k = 0; k < kKeys; k++) {
            wchar_t key[32];
            swprintf_s(key, L"%hs", kNames[k]);
            int v = (int)GetPrivateProfileIntW(sec, key, -1, ini.c_str());
            if (v != -1) {
                if (v < kMin[k]) v = kMin[k];
                if (v > kMax[k]) v = kMax[k];
                n++;
            }
            g_val[s][k] = v;
        }
    }
    Logf("stagecfg: %d per-stage overrides read", n);
}

bool Set(int stage, const char* key, int value) {
    Init();
    int k = KeyOf(key);
    if (k < 0 || stage < 0 || stage >= kStages) return false;
    if (value != -1) {
        if (value < kMin[k]) value = kMin[k];
        if (value > kMax[k]) value = kMax[k];
    }
    InterlockedExchange(&g_val[stage][k], value);
    if (!g_ini.empty()) {
        wchar_t sec[16], wkey[32], v[16];
        swprintf_s(sec, L"stage%02X", stage);
        swprintf_s(wkey, L"%hs", key);
        swprintf_s(v, L"%d", value);
        WritePrivateProfileStringW(sec, wkey, value == -1 ? nullptr : v, g_ini.c_str());
    }
    Logf("stagecfg: stage %02X %s = %d%s", stage, key, value, value == -1 ? " (global / default)" : "");
    return true;
}

std::string Json() {
    Init();
    std::string o = "{\"keys\":[";
    for (int k = 0; k < kKeys; k++) o += std::string(k ? "," : "") + "\"" + kNames[k] + "\"";
    o += "],\"stages\":{";
    bool firstS = true;
    for (int s = 0; s < kStages; s++) {
        std::string inner;
        for (int k = 0; k < kKeys; k++) {
            int v = g_val[s][k];
            if (v == -1) continue;
            inner += std::string(inner.empty() ? "" : ",") + "\"" + kNames[k] + "\":" + std::to_string(v);
        }
        if (inner.empty()) continue;
        char id[4];
        sprintf_s(id, "%02X", s);
        o += std::string(firstS ? "" : ",") + "\"" + id + "\":{" + inner + "}";
        firstS = false;
    }
    o += "},\"defaults\":{";
    bool firstD = true;
    for (int s = 0; s < kStages; s++) {
        int sh = Defaults(s, kShade), rf = Defaults(s, kReflect), au = Defaults(s, kAuroraSize);
        if (!sh && !rf && !au) continue;
        char id[4];
        sprintf_s(id, "%02X", s);
        o += std::string(firstD ? "" : ",") + "\"" + id + "\":{\"shade\":" + std::to_string(sh) + ",\"reflect\":" +
             std::to_string(rf) + ",\"auroraSize\":" + std::to_string(au) + "}";
        firstD = false;
    }
    return o + "}}";
}

int Override(int stage, Key k) {
    Init();
    if (stage < 0 || stage >= kStages || k < 0 || k >= kKeys) return -1;
    return int(g_val[stage][k]);
}

namespace {
volatile LONG g_cstStage = -1;     // a custom stage stands in for this stage: its own settings (g_cst) replace its [stageXX]
volatile LONG g_cst[kKeys];
int Or(int stage, Key k, int global) {
    if (stage >= 0 && stage == g_cstStage) { const int c = int(g_cst[k]); return c == -1 ? global : c; }
    int v = Override(stage, k);
    return v == -1 ? global : v;
}
}  // namespace

void SetCustom(int stage, const int vals[kKeys]) {
    if (stage >= 0 && vals) for (int k = 0; k < kKeys; k++) InterlockedExchange(&g_cst[k], vals[k]);
    InterlockedExchange(&g_cstStage, stage);
}

bool Fx(int stage) { return Or(stage, kFx, atmos::Fx() ? 1 : 0) != 0; }
int FxStrength(int stage) { return Or(stage, kFxStrength, atmos::FxStrength()); }
bool Light(int stage) { return Or(stage, kLight, atmos::Light() ? 1 : 0) != 0; }
int LightStrength(int stage) { return Or(stage, kLightStrength, atmos::LightStrength()); }
int FighterLight(int stage) { return Or(stage, kFighterLight, shaderfx::LightMode()); }
int RimStyle(int stage) { return Or(stage, kRimStyle, shaderfx::RimStyle()); }
int NormalSmooth(int stage) { return Or(stage, kNormalSmooth, shaderfx::NormalSmooth()); }
int Shade(int stage) { return Or(stage, kShade, Defaults(stage, kShade) < 0 ? 0 : Defaults(stage, kShade)); }
int Reflect(int stage) { return Or(stage, kReflect, Defaults(stage, kReflect) < 0 ? 0 : Defaults(stage, kReflect)); }
int AuroraSize(int stage) { return Or(stage, kAuroraSize, Defaults(stage, kAuroraSize) < 0 ? 0 : Defaults(stage, kAuroraSize)); }

}  // namespace stagecfg
