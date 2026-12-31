#include "presets.h"
#include <windows.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace presets {
namespace {

std::wstring g_path;
void (*g_log)(const char*) = nullptr;
SRWLOCK g_fileLock = SRWLOCK_INIT;   // file reads / writes (editor thread + game thread)
volatile LONG g_want = 1;            // bumped by every write; the game thread reloads when it differs
LONG g_have = 0;
int g_gen = 0;
std::vector<Preset> g_list[kLists];
std::string KeyOf(int list) { return list <= kMaxSize ? std::to_string(list) : list == kBossList ? "boss" : "c" + std::to_string(list - kChalList); }
const char* const kBossKeys[kBossVals] = {"size", "damage", "meter", "blocking", "armor", "breakBy", "breakDamage", "armorBack", "health"};
constexpr int kBossMin[kBossVals] = {100, 100, 100, 0, 1, 0, 5, 3, 100}, kBossMax[kBossVals] = {300, 300, 500, 2, 5, 1, 20, 15, 900};

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}

// ---- Minimal JSON reader (objects, arrays, strings, numbers, true / false / null) --------------------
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
    bool ok = true;
    void Ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++; }
    bool Lit(const char* w) {
        size_t n = strlen(w);
        if (size_t(end - p) >= n && !memcmp(p, w, n)) { p += n; return true; }
        return false;
    }
    void PutUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) out += char(cp);
        else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 63)); }
        else { out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 63)); out += char(0x80 | (cp & 63)); }
    }
    bool Str(std::string& out) {
        if (p >= end || *p != '"') return false;
        p++;
        while (p < end && *p != '"') {
            char c = *p++;
            if (c != '\\') { out += c; continue; }
            if (p >= end) return false;
            char e = *p++;
            switch (e) {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                if (end - p < 4) return false;
                char h[5] = {p[0], p[1], p[2], p[3], 0};
                p += 4;
                PutUtf8(out, unsigned(strtoul(h, nullptr, 16)));
                break;
            }
            default: out += e; break;
            }
        }
        if (p >= end) return false;
        p++;
        return true;
    }
    bool Val(J& v, int depth) {
        if (depth > 16) return false;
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

int Int(const J* v, int def) { return v && v->t == J::Num ? int(v->n) : def; }
std::string Text(const J* v) { return v && v->t == J::Str ? v->s : std::string(); }

// The document -> preset lists. Invalid entries are skipped (false only when it isn't a preset file).
bool Decode(const std::string& text, std::vector<Preset> out[kLists], std::string* err) {
    for (int i = 0; i < kLists; i++) out[i].clear();
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) return true;   // empty file = no presets
    Parser ps{text.data(), text.data() + text.size()};
    J root;
    if (!ps.Val(root, 0) || root.t != J::Obj) { if (err) *err = "not a JSON object"; return false; }
    const J* all = root.Get("presets");
    if (!all) return true;
    if (all->t != J::Obj) { if (err) *err = "\"presets\" must be an object"; return false; }
    for (int list = 1; list <= kLists; list++) {
        const int size = ListSize(list);
        const J* lst = all->Get(KeyOf(list).c_str());
        if (!lst || lst->t != J::Arr) continue;
        for (const J& e : lst->a) {
            if (e.t != J::Obj) continue;
            const J* picks = e.Get("picks");
            if (!picks || picks->t != J::Arr || int(picks->a.size()) != size) continue;
            Preset p;
            p.size = size;
            p.list = list;
            if (const J* b = e.Get("boss"); list == kBossList && b && b->t == J::Obj)
                for (int k = 0; k < kBossVals; k++) p.boss[k] = (std::max)(kBossMin[k], (std::min)(kBossMax[k], Int(b->Get(kBossKeys[k]), p.boss[k])));
            p.name = Text(e.Get("name"));
            if (p.name.size() > 64) p.name.resize(64);
            bool good = true;
            for (int k = 0; k < size; k++) {
                const J& pk = picks->a[size_t(k)];
                if (pk.t != J::Obj) { good = false; break; }
                Pick& q = p.picks[k];
                q.ch = Int(pk.Get("char"), -1);
                q.skin = Text(pk.Get("skin"));
                if (q.skin.size() > 64) q.skin.resize(64);
                q.color = Int(pk.Get("color"), 0);
                q.assist = Int(pk.Get("assist"), 0);
                if (q.ch < 0 || q.ch > 0x3A || q.color < 0 || q.color > 5 || q.assist < 0 || q.assist > 2) good = false;
                // (Duplicates on a team are allowed since 2026-11-24: vsel enters them past MvC2's own check.)
            }
            if (good) out[list - 1].push_back(p);
        }
    }
    return true;
}

void Esc(std::string& o, const std::string& s) {
    o += '"';
    for (unsigned char c : s) {
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
        else o += char(c);
    }
    o += '"';
}

std::string Encode(const std::vector<Preset> lists[kLists]) {
    std::string o = "{\"version\":1,\"presets\":{";
    for (int list = 1; list <= kLists; list++) {
        const int size = ListSize(list);
        if (list > 1) o += ",";
        o += "\"" + KeyOf(list) + "\":[";
        const auto& l = lists[list - 1];
        for (size_t i = 0; i < l.size(); i++) {
            const Preset& p = l[i];
            o += i ? ",\n  {\"name\":" : "\n  {\"name\":";
            Esc(o, p.name);
            o += ",\"picks\":[";
            for (int k = 0; k < size; k++) {
                const Pick& q = p.picks[k];
                if (k) o += ",";
                o += "{\"char\":" + std::to_string(q.ch) + ",\"skin\":";
                Esc(o, q.skin);
                o += ",\"color\":" + std::to_string(q.color) + ",\"assist\":" + std::to_string(q.assist) + "}";
            }
            o += "]";
            if (list == kBossList) {
                o += ",\"boss\":{";
                for (int k = 0; k < kBossVals; k++) o += std::string(k ? ",\"" : "\"") + kBossKeys[k] + "\":" + std::to_string(p.boss[k]);
                o += "}";
            }
            o += "}";
        }
        o += l.empty() ? "]" : "\n]";
    }
    o += "}}\n";
    return o;
}

bool ReadFileText(std::string* out) {
    out->clear();
    FILE* f = nullptr;
    if (g_path.empty() || _wfopen_s(&f, g_path.c_str(), L"rb") || !f) return false;
    char buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && out->size() < 8 * 1024 * 1024) out->append(buf, n);
    fclose(f);
    if (out->compare(0, 3, "\xEF\xBB\xBF") == 0) out->erase(0, 3);   // (saved by a text editor as "UTF-8 with BOM")
    return true;
}

// Writes via a temp file + rename, so a crash never leaves half a file. Caller holds g_fileLock.
bool WriteFileText(const std::string& text) {
    if (g_path.empty()) return false;
    std::wstring tmp = g_path + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") || !f) return false;
    bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = fclose(f) == 0 && ok;
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    if (!MoveFileExW(tmp.c_str(), g_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

void Ensure() {
    LONG want = g_want;
    if (want == g_have) return;
    g_have = want;
    std::string text, err;
    AcquireSRWLockShared(&g_fileLock);
    bool have = ReadFileText(&text);
    ReleaseSRWLockShared(&g_fileLock);
    if (!have) text.clear();
    if (!Decode(text, g_list, &err)) Logf("presets: %ls unreadable (%s)", g_path.c_str(), err.c_str());
    g_gen++;
    size_t chal = 0;
    for (int n = 1; n <= 5; n++) chal += g_list[kChalList + n - 1].size();
    Logf("presets: loaded %zu / %zu / %zu / %zu (1 / 2 / 3 / 6 fighters), %zu boss, %zu challengers", g_list[0].size(), g_list[1].size(), g_list[2].size(), g_list[5].size(), g_list[kBossList - 1].size(), chal);
}

}  // namespace

bool Same(const Preset& a, const Preset& b) {
    if (a.size != b.size) return false;
    if (a.list == kBossList) for (int k = 0; k < kBossVals; k++) if (a.boss[k] != b.boss[k]) return false;
    for (int k = 0; k < a.size; k++) {
        const Pick &x = a.picks[k], &y = b.picks[k];
        if (x.ch != y.ch || x.skin != y.skin || x.assist != y.assist) return false;
        if (x.skin.empty() && x.color != y.color) return false;
    }
    return true;
}

void SetPath(const std::wstring& file) { g_path = file; InterlockedIncrement(&g_want); }
void SetLog(void (*log)(const char*)) { g_log = log; }

const std::vector<Preset>& List(int list) {
    Ensure();
    return g_list[(std::max)(1, (std::min)(kLists, list)) - 1];
}

int Generation() { Ensure(); return g_gen; }

int Add(const Preset& p) {
    const int list = p.list ? p.list : p.size;
    if (p.size < 1 || p.size > kMaxSize || list < 1 || list > kLists || ListSize(list) != p.size) return -1;
    AcquireSRWLockExclusive(&g_fileLock);
    // Re-read under the lock (the editor may have written since the last load).
    std::string text, err;
    std::vector<Preset> lists[kLists];
    if (!ReadFileText(&text)) {
        text.clear();
        if (GetFileAttributesW(g_path.c_str()) != INVALID_FILE_ATTRIBUTES) {   // there, but another program holds it: never start a new one
            ReleaseSRWLockExclusive(&g_fileLock);
            Logf("presets: not saved, %ls can't be read right now", g_path.c_str());
            return -1;
        }
    }
    if (!Decode(text, lists, &err)) {
        ReleaseSRWLockExclusive(&g_fileLock);
        Logf("presets: not saved, %ls unreadable (%s)", g_path.c_str(), err.c_str());
        return -1;
    }
    for (const Preset& q : lists[list - 1])
        if (Same(p, q)) { ReleaseSRWLockExclusive(&g_fileLock); return 0; }
    lists[list - 1].push_back(p);
    bool ok = WriteFileText(Encode(lists));
    ReleaseSRWLockExclusive(&g_fileLock);
    InterlockedIncrement(&g_want);
    Logf("presets: %s \"%s\" (%d fighters)", ok ? "saved" : "could not save", p.name.c_str(), p.size);
    return ok ? 1 : -1;
}

std::string ReadJson() {
    std::string text, err;
    std::vector<Preset> lists[kLists];
    AcquireSRWLockShared(&g_fileLock);
    bool have = ReadFileText(&text);
    ReleaseSRWLockShared(&g_fileLock);
    if (!have || !Decode(text, lists, &err)) for (auto& l : lists) l.clear();
    return Encode(lists);   // normalised (only valid entries)
}

bool WriteJson(const std::string& json, std::string* err) {
    std::vector<Preset> lists[kLists];
    if (!Decode(json, lists, err)) return false;
    AcquireSRWLockExclusive(&g_fileLock);
    // A file that can't be read (a slip while editing it by hand) shows as empty in the editor: kept as .bad before it is replaced.
    std::string old, why;
    std::vector<Preset> was[kLists];
    if (ReadFileText(&old) && !Decode(old, was, &why)) {
        const bool kept = CopyFileW(g_path.c_str(), (g_path + L".bad").c_str(), FALSE) != FALSE;
        Logf("presets: the old file was unreadable (%s), %s", why.c_str(), kept ? "kept as party_presets.json.bad" : "and no copy could be made: not replaced");
        if (!kept) { ReleaseSRWLockExclusive(&g_fileLock); if (err) *err = "the old presets file can't be read"; return false; }
    }
    bool ok = WriteFileText(Encode(lists));
    ReleaseSRWLockExclusive(&g_fileLock);
    InterlockedIncrement(&g_want);
    if (!ok && err) *err = "file not written";
    Logf("presets: editor %s the presets (%zu / %zu / %zu / %zu)", ok ? "saved" : "could not save", lists[0].size(), lists[1].size(), lists[2].size(), lists[5].size());
    return ok;
}

}  // namespace presets
