#include "fxcolors.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "fxdefaults.h"

namespace fxcolors {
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

constexpr int kChars = 0x3B;
std::wstring g_path;
SRWLOCK g_lock = SRWLOCK_INIT;
bool g_user[kChars] = {};
uint16_t g_userMask[kChars][8] = {};
volatile LONG g_gen = 0;
bool g_loaded = false;

// {"XX":[8 numbers], ...} inside the "user" object of s -> u / um. Returns how many characters were read.
int ParseUser(const std::string& s, bool* u, uint16_t (*um)[8]) {
    size_t k = s.find("\"user\"");
    if (k == std::string::npos) return 0;
    size_t pos = s.find('{', k);
    if (pos == std::string::npos) return 0;
    int n = 0;
    for (pos++; pos < s.size();) {
        size_t q = s.find_first_of("\"}", pos);
        if (q == std::string::npos || s[q] == '}') break;
        size_t qe = s.find('"', q + 1);
        if (qe == std::string::npos) break;
        int ch = int(strtol(s.substr(q + 1, qe - q - 1).c_str(), nullptr, 16));
        size_t lb = s.find('[', qe), rb = lb == std::string::npos ? lb : s.find(']', lb);
        if (rb == std::string::npos) break;
        uint16_t m[8] = {};
        int got = 0;
        for (size_t j = lb + 1; j < rb && got < 8; j++) {
            if (s[j] >= '0' && s[j] <= '9') {
                char* end = nullptr;
                m[got++] = uint16_t(strtoul(s.c_str() + j, &end, 10) & 0xFFFE);
                j = size_t(end - s.c_str()) - 1;
            }
        }
        if (got == 8 && ch >= 0 && ch < kChars) {
            u[ch] = true;
            memcpy(um[ch], m, sizeof(m));
            n++;
        }
        pos = rb + 1;
    }
    return n;
}

std::string UserJson(const bool* u, const uint16_t (*um)[8]) {
    std::string j = "{";
    bool first = true;
    for (int ch = 0; ch < kChars; ch++) {
        if (!u[ch]) continue;
        char b[96];
        sprintf_s(b, "%s\"%02X\":[%u,%u,%u,%u,%u,%u,%u,%u]", first ? "" : ",", ch, um[ch][0], um[ch][1], um[ch][2],
                  um[ch][3], um[ch][4], um[ch][5], um[ch][6], um[ch][7]);
        j += b;
        first = false;
    }
    return j + "}";
}

void LoadOnce() {
    if (g_loaded) return;
    AcquireSRWLockExclusive(&g_lock);
    if (!g_loaded) {
        g_loaded = true;
        FILE* f = nullptr;
        if (!g_path.empty() && _wfopen_s(&f, g_path.c_str(), L"rb") == 0 && f) {
            std::string s;
            char b[4096];
            size_t n;
            while ((n = fread(b, 1, sizeof(b), f)) > 0 && s.size() < 1024 * 1024) s.append(b, n);
            fclose(f);
            int got = ParseUser(s, g_user, g_userMask);
            Logf("fxcolors: %d character(s) with the user's effect colours", got);
        }
    }
    ReleaseSRWLockExclusive(&g_lock);
}

const uint16_t* Default(int ch) {
    for (const FxDefault& d : kFxDefaults)
        if (d.ch == ch) return d.m;
    return nullptr;
}

}  // namespace

void SetFile(const std::wstring& path) { g_path = path; }
void SetLog(void (*log)(const char*)) { g_log = log; }
int Generation() { return int(g_gen); }

bool Masks(int ch, uint16_t out[8]) {
    if (ch < 0 || ch >= kChars) return false;
    LoadOnce();
    AcquireSRWLockShared(&g_lock);
    bool ok = g_user[ch];
    if (ok) memcpy(out, g_userMask[ch], 16);
    ReleaseSRWLockShared(&g_lock);
    if (ok) return true;
    const uint16_t* d = Default(ch);
    if (!d) return false;
    memcpy(out, d, 16);
    return true;
}

bool PoseMasks(int ch, uint16_t out[8]) {
    for (const FxDefault& d : kFxPoses)
        if (d.ch == ch) { memcpy(out, d.m, 16); return true; }
    return false;
}

std::string ReadJson() {
    LoadOnce();
    std::string j = "{\"defaults\":{";
    bool first = true;
    for (const FxDefault& d : kFxDefaults) {
        char b[96];
        sprintf_s(b, "%s\"%02X\":[%u,%u,%u,%u,%u,%u,%u,%u]", first ? "" : ",", d.ch, d.m[0], d.m[1], d.m[2], d.m[3],
                  d.m[4], d.m[5], d.m[6], d.m[7]);
        j += b;
        first = false;
    }
    AcquireSRWLockShared(&g_lock);
    j += "},\"user\":" + UserJson(g_user, g_userMask) + "}";
    ReleaseSRWLockShared(&g_lock);
    return j;
}

bool WriteJson(const std::string& body, std::string* err) {
    LoadOnce();
    bool u[kChars] = {};
    uint16_t um[kChars][8] = {};
    if (body.find("\"user\"") == std::string::npos) { if (err) *err = "no \"user\""; return false; }
    int n = ParseUser(body, u, um);
    const std::string text = "{\"version\":1,\"user\":" + UserJson(u, um) + "}\n";
    FILE* f = nullptr;
    if (g_path.empty() || _wfopen_s(&f, g_path.c_str(), L"wb") || !f) { if (err) *err = "can't write"; return false; }
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
    AcquireSRWLockExclusive(&g_lock);
    memcpy(g_user, u, sizeof(u));
    memcpy(g_userMask, um, sizeof(um));
    ReleaseSRWLockExclusive(&g_lock);
    InterlockedIncrement(&g_gen);
    Logf("fxcolors: saved the user's effect colours (%d character(s))", n);
    return true;
}

}  // namespace fxcolors
