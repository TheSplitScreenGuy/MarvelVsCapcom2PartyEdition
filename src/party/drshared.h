// Danger Room presets + stage filters: the parts the game (drset.cpp, vsel.cpp) and the editor's server (editsrv.cpp, also
// in party_editor.exe) share (TheSplitScreenGuy 2026-12-24).
//
// <game>\party_stages\dangerroom_presets.json, made / changed ONLY in the editor (the game reads it):
//   {"version": 1, "presets": [{"name": "Floor breakers",
//     "stages": {"mode": "auto" (every stage that passes, new ones join by themselves) | "list" (only "list", in its order),
//                "list": [stage ids], "offTabs": ["X-MEN"], "off": [stage ids],
//                "floor": 0 any / 1 only with floor breaks / 2 none, "favOnly": bool, "ledges" / "moving" / "sounds" / "events" / "voids":
//                0 any / 1 only with / 2 only without, "size": 0 any / 1 big / 2 small,
//                "order": 0 shuffled / 1 in order, "secs": as dangerroom.ini, "platforms": 0..2, "startFloor": 0 | 1},
//     "music": {"offGames": [..], "off": [song files], "switch": 0 | 1, "favOnly": bool}}]}
// Missing keys = 0 / false / empty. No file yet: whoever looks first (game or editor) writes the starter presets; an empty
// list stays empty.
#pragma once
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace drset {

constexpr size_t kMaxPresets = 200, kMaxPresetName = 40;   // (name: characters, not bytes)

inline const char* StarterPresets() {
    return
        "{\"version\":1,\"presets\":[\n"
        "{\"name\":\"Quick tour\",\"stages\":{\"mode\":\"auto\",\"secs\":15,\"startFloor\":1},\"music\":{\"switch\":0}},\n"
        "{\"name\":\"Floor breakers\",\"stages\":{\"mode\":\"auto\",\"floor\":1,\"secs\":60},\"music\":{\"switch\":1}},\n"
        "{\"name\":\"Arcade classics\",\"stages\":{\"mode\":\"auto\",\"offTabs\":[\"MVC2\",\"CUSTOM\"],\"secs\":25},"
        "\"music\":{\"offGames\":[\"MVC2\",\"CUSTOM\"],\"switch\":1}},\n"
        "{\"name\":\"Platform party\",\"stages\":{\"mode\":\"auto\",\"ledges\":1,\"platforms\":0,\"secs\":25},\"music\":{\"switch\":0}}\n"
        "]}\n";
}

// ---- a small JSON reader ----
struct J {
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
    double n = 0;
    std::string s;
    std::vector<J> a;
    std::vector<std::pair<std::string, J>> o;
    const J* Get(const char* k) const {
        if (t == Obj) for (const auto& e : o) if (e.first == k) return &e.second;
        return nullptr;
    }
    int Int(const char* k, int def, int lo, int hi) const {   // out of range / wrong type = def
        const J* v = Get(k);
        if (!v || (v->t != Num && v->t != Bool) || !(v->n >= lo && v->n <= hi)) return def;
        return int(v->n);
    }
    double Dbl(const char* k, double def) const { const J* v = Get(k); return v && v->t == Num ? v->n : def; }
    bool Flag(const char* k, bool def) const { const J* v = Get(k); return v && (v->t == Num || v->t == Bool) ? v->n != 0 : def; }
    std::string Text(const char* k) const { const J* v = Get(k); return v && v->t == Str ? v->s : std::string(); }
};
struct JParser {
    const char* p;
    const char* end;
    void Ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++; }
    bool Lit(const char* w) {
        const size_t n = strlen(w);
        if (size_t(end - p) >= n && !memcmp(p, w, n)) { p += n; return true; }
        return false;
    }
    bool Str(std::string& out) {
        if (p >= end || *p != '"') return false;
        for (p++; p < end && *p != '"';) {
            const char* q = p;
            while (q < end && *q != '"' && *q != '\\') q++;
            out.append(p, size_t(q - p));
            p = q;
            if (p >= end || *p == '"') break;
            if (++p >= end) return false;
            const char e = *p++;
            if (e == 'u') {
                if (end - p < 4) return false;
                const char h[5] = {p[0], p[1], p[2], p[3], 0};
                p += 4;
                const unsigned cp = unsigned(strtoul(h, nullptr, 16));
                if (cp < 0x80) out += char(cp);
                else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 63)); }
                else { out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 63)); out += char(0x80 | (cp & 63)); }
            } else out += e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == 'b' ? '\b' : e == 'f' ? '\f' : e;
        }
        if (p >= end) return false;
        p++;
        return true;
    }
    bool Val(J& v, int depth) {
        if (depth > 24) return false;
        Ws();
        if (p >= end) return false;
        if (*p == '{' || *p == '[') {
            const bool obj = *p == '{';
            const char close = obj ? '}' : ']';
            v.t = obj ? J::Obj : J::Arr;
            p++; Ws();
            if (p < end && *p == close) { p++; return true; }
            for (;;) {
                std::string k;
                if (obj) {
                    Ws();
                    if (!Str(k)) return false;
                    Ws();
                    if (p >= end || *p != ':') return false;
                    p++;
                }
                J c;
                if (!Val(c, depth + 1)) return false;
                if (obj) v.o.emplace_back(std::move(k), std::move(c)); else v.a.push_back(std::move(c));
                Ws();
                if (p >= end) return false;
                if (*p == ',') { p++; continue; }
                if (*p != close) return false;
                p++;
                return true;
            }
        }
        if (*p == '"') { v.t = J::Str; return Str(v.s); }
        if (Lit("true")) { v.t = J::Bool; v.n = 1; return true; }
        if (Lit("false")) { v.t = J::Bool; return true; }
        if (Lit("null")) return true;
        char b[40];
        size_t n = 0;
        while (n < 39 && p + n < end && (isalnum(static_cast<unsigned char>(p[n])) || strchr("+-.", p[n]))) { b[n] = p[n]; n++; }
        b[n] = 0;
        char* e = nullptr;
        v.n = strtod(b, &e);
        if (e == b) return false;
        p += e - b;
        v.t = J::Num;
        return true;
    }
};
inline bool Parse(const std::string& text, J* out) {   // the whole text is one JSON value
    size_t b = text.size() >= 3 && !memcmp(text.data(), "\xEF\xBB\xBF", 3) ? 3 : 0;
    JParser ps{text.data() + b, text.data() + text.size()};
    if (!ps.Val(*out, 0)) return false;
    ps.Ws();
    return ps.p == ps.end;
}
// A preset file the game can use? (the server refuses to save anything else)
inline bool PresetsOk(const std::string& text, std::string* why) {
    J j;
    if (!Parse(text, &j) || j.t != J::Obj) { *why = "not valid json"; return false; }
    const J* l = j.Get("presets");
    if (!l || l->t != J::Arr) { *why = "no presets list"; return false; }
    if (l->a.size() > kMaxPresets) { *why = "too many presets (" + std::to_string(kMaxPresets) + " at most)"; return false; }
    for (const J& p : l->a) {
        if (p.t != J::Obj || p.Text("name").find_first_not_of(' ') == std::string::npos) { *why = "a preset has no name"; return false; }
        const J *s = p.Get("stages"), *m = p.Get("music");
        if ((s && s->t != J::Obj) || (m && m->t != J::Obj)) { *why = "a preset is broken"; return false; }
    }
    return true;
}

// ---- what a stage has, for the filters (from its stage.json) ----
constexpr int kHasLedges = 1;    // platforms to stand on (Hero Clash)
constexpr int kIsMoving = 2;     // the whole scene travels (a ride, a train, a lift)
constexpr int kHasSounds = 4;    // its own sounds
constexpr int kHasEvents = 8;    // triggers with effects: things happen during the match
constexpr int kIsSmall = 16;     // the camera can't zoom out all the way (maxWidth under 1700)
constexpr int kHasVoid = 32;     // heroes can fall to their death in Hero Clash: no floor, or kill boxes (TheSplitScreenGuy 2026-12-26)
inline int StageTraits(const std::string& id, const J& j) {
    int f = 0;
    if (id.rfind("decoded-river-raft", 0) == 0 || id.rfind("decoded-airship", 0) == 0) f |= kIsMoving;   // (their scenery is 3D models)
    int far_ = 0;
    if (const J* ls = j.Get("layers"); ls && ls->t == J::Arr)
        for (const J& l : ls->a) {
            if (!l.Flag("visible", true)) continue;
            if (l.Flag("platform", false)) f |= kHasLedges;
            if (const J* bs = l.Get("colliders"); bs && bs->t == J::Arr)
                for (const J& b : bs->a) if (b.t == J::Arr && b.a.size() > 5 && b.a[5].t == J::Num && b.a[5].n == 1) f |= kHasVoid;
            const J* ks = l.Get("keys");
            if (!ks || ks->t != J::Arr || ks->a.size() < 2 || !l.Text("model").empty()) continue;
            for (const char* ax : {"x", "y"}) {
                const double own = l.Dbl(ax, 0);
                double lo = 1e30, hi = -1e30;
                for (const J& k : ks->a) { const double v = k.Dbl(ax, own); if (v < lo) lo = v; if (v > hi) hi = v; }
                if (hi - lo >= 4800) { far_++; break; }
            }
        }
    if (far_ >= 2) f |= kIsMoving;
    if (const J* am = j.Get("ambient"); am && !am->Text("file").empty()) f |= kHasSounds;
    if (const J* ts = j.Get("triggers"); ts && ts->t == J::Arr)
        for (const J& t : ts->a)
            if (const J* fs = t.Get("effects"); fs && fs->t == J::Arr && !fs->a.empty()) {
                f |= kHasEvents;
                for (const J& e : fs->a) if (e.Text("target") == "sound") f |= kHasSounds;
            }
    if (j.Flag("noFloor", false)) f |= kHasVoid;
    const double mw = j.Dbl("maxWidth", 0);
    if (mw > 0 && mw < 1700) f |= kIsSmall;
    return f;
}
inline int StageTraits(const std::string& id, const std::string& text) {
    J j;
    return Parse(text, &j) ? StageTraits(id, j) : 0;
}

}  // namespace drset
