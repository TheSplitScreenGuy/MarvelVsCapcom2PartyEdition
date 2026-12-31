// "Is there a newer version?" for both installers (TheSplitScreenGuy 2026-12-29): reads GitHub's list of releases, compares the
// version numbers in the tags with ../version.h and collects the release notes. The programs do the network part themselves
// (Windows: WinHTTP, Linux: the system's curl). Standard library only.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include "../version.h"

namespace update {

constexpr char kReleases[] = "https://api.github.com/repos/TheSplitScreenGuy/MarvelVsCapcom2PartyEdition/releases?per_page=30";
constexpr char kDownloads[] = "https://github.com/TheSplitScreenGuy/MarvelVsCapcom2PartyEdition/releases/download/";   // nothing else is ever downloaded
constexpr char kPage[] = "github.com/TheSplitScreenGuy/MarvelVsCapcom2PartyEdition/releases";

// ---- JSON, only what the answer needs
struct Json {
    enum Kind { kNull, kBool, kNum, kStr, kArr, kObj } kind = kNull;
    bool b = false;
    std::string s;   // string, or a number's text
    std::vector<Json> arr;
    std::vector<std::pair<std::string, Json>> obj;
    const Json& operator[](const char* k) const {
        static const Json none;
        for (const auto& p : obj) if (p.first == k) return p.second;
        return none;
    }
};
class JsonReader {
public:
    explicit JsonReader(const std::string& t) : p_(t.data()), e_(t.data() + t.size()) {}
    bool Read(Json& v) { return Value(v, 0) && (Space(), p_ == e_); }
private:
    const char *p_, *e_;
    void Space() { while (p_ < e_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\n' || *p_ == '\r')) p_++; }
    bool Word(const char* w) { const size_t n = strlen(w); if (size_t(e_ - p_) < n || memcmp(p_, w, n) != 0) return false; p_ += n; return true; }
    bool Hex(uint32_t& u) {
        if (e_ - p_ < 4) return false;
        u = 0;
        for (int i = 0; i < 4; i++) {
            const char c = *p_++;
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return false;
            u = u * 16 + uint32_t(d);
        }
        return true;
    }
    static void Utf8(std::string& s, uint32_t u) {
        if (u < 0x80) s += char(u);
        else if (u < 0x800) { s += char(0xC0 | (u >> 6)); s += char(0x80 | (u & 63)); }
        else if (u < 0x10000) { s += char(0xE0 | (u >> 12)); s += char(0x80 | ((u >> 6) & 63)); s += char(0x80 | (u & 63)); }
        else { s += char(0xF0 | (u >> 18)); s += char(0x80 | ((u >> 12) & 63)); s += char(0x80 | ((u >> 6) & 63)); s += char(0x80 | (u & 63)); }
    }
    bool Str(std::string& s) {
        if (p_ >= e_ || *p_ != '"') return false;
        for (p_++; p_ < e_ && *p_ != '"';) {
            if (*p_ != '\\') { s += *p_++; continue; }
            if (++p_ >= e_) return false;
            const char c = *p_++;
            if (c == 'n') s += '\n';
            else if (c == 't') s += '\t';
            else if (c == 'r' || c == 'b' || c == 'f') continue;
            else if (c == 'u') {
                uint32_t u, lo;
                if (!Hex(u)) return false;
                if (u >= 0xD800 && u < 0xDC00) {
                    if (e_ - p_ < 6 || p_[0] != '\\' || p_[1] != 'u') return false;
                    p_ += 2;
                    if (!Hex(lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
                    u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                }
                Utf8(s, u);
            } else s += c;
        }
        if (p_ >= e_) return false;
        p_++;
        return true;
    }
    bool Value(Json& v, int depth) {
        if (depth > 32) return false;
        Space();
        if (p_ >= e_) return false;
        if (*p_ == '"') { v.kind = Json::kStr; return Str(v.s); }
        if (*p_ == '{' || *p_ == '[') {
            const bool obj = *p_++ == '{';
            const char end = obj ? '}' : ']';
            v.kind = obj ? Json::kObj : Json::kArr;
            Space();
            if (p_ < e_ && *p_ == end) { p_++; return true; }
            for (;;) {
                Json* to;
                if (obj) {
                    Space();
                    std::string k;
                    if (!Str(k)) return false;
                    Space();
                    if (p_ >= e_ || *p_++ != ':') return false;
                    v.obj.emplace_back(std::move(k), Json());
                    to = &v.obj.back().second;
                } else { v.arr.emplace_back(); to = &v.arr.back(); }
                if (!Value(*to, depth + 1)) return false;
                Space();
                if (p_ >= e_) return false;
                const char c = *p_++;
                if (c == end) return true;
                if (c != ',') return false;
            }
        }
        if (Word("true")) { v.kind = Json::kBool; v.b = true; return true; }
        if (Word("false")) { v.kind = Json::kBool; return true; }
        if (Word("null")) return true;
        v.kind = Json::kNum;
        while (p_ < e_ && ((*p_ >= '0' && *p_ <= '9') || strchr("+-.eE", *p_))) v.s += *p_++;
        return !v.s.empty();
    }
};

// ---- versions: "Version1.0", "V1.0.1.1", "1.0.3" -> numbers; missing parts count as 0
inline std::vector<int> Numbers(const std::string& tag) {
    std::vector<int> n;
    size_t i = 0;
    while (i < tag.size() && !(tag[i] >= '0' && tag[i] <= '9')) i++;
    while (i < tag.size() && tag[i] >= '0' && tag[i] <= '9') {
        int k = 0;
        for (; i < tag.size() && tag[i] >= '0' && tag[i] <= '9'; i++) k = (std::min)(k * 10 + (tag[i] - '0'), 100000);
        n.push_back(k);
        if (i < tag.size() && tag[i] == '.') i++;
    }
    return n;
}
inline int Compare(const std::vector<int>& a, const std::vector<int>& b) {
    for (size_t i = 0; i < (std::max)(a.size(), b.size()); i++) {
        const int x = i < a.size() ? a[i] : 0, y = i < b.size() ? b[i] : 0;
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}
inline std::string Show(const std::vector<int>& n) { std::string s; for (size_t i = 0; i < n.size(); i++) s += (i ? "." : "") + std::to_string(n[i]); return s; }

// Release notes are Markdown: headings, bold, code marks and links become plain text.
inline std::string Plain(const std::string& md) {
    std::string out;
    size_t i = 0;
    while (i <= md.size()) {
        size_t e = md.find('\n', i);
        if (e == std::string::npos) e = md.size();
        std::string l = md.substr(i, e - i);
        i = e + 1;
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        size_t h = 0;
        while (h < l.size() && l[h] == '#') h++;
        if (h && h < l.size() && l[h] == ' ') l.erase(0, h + 1);
        size_t sp = l.find_first_not_of(' ');
        if (sp != std::string::npos && sp + 1 < l.size() && (l[sp] == '*' || l[sp] == '+') && l[sp + 1] == ' ') l[sp] = '-';
        std::string t;
        for (size_t k = 0; k < l.size(); k++) {
            if (l.compare(k, 2, "**") == 0) { k++; continue; }
            if (l[k] == '`') continue;
            if (l[k] == '[' || l.compare(k, 2, "![") == 0) {   // [text](address) -> text; a picture -> nothing
                const bool pic = l[k] == '!';
                const size_t a = l.find("](", k), b = a == std::string::npos ? a : l.find(')', a);
                if (b != std::string::npos) { if (!pic) t += l.substr(k + 1, a - k - 1); k = b; continue; }
            }
            t += l[k];
        }
        out += t + "\n";
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return out;
}

struct Info {
    bool ok = false;      // GitHub's answer could be read
    bool newer = false;   // there is a newer release with a file for this system
    std::string version, notes, file, url, sha256;
    uint64_t size = 0;
};
// mine: this program's version; ownSize: its file size (the very same file on GitHub is never "newer", whatever its tag says).
inline Info Read(const std::string& json, const std::string& mine, bool windows, uint64_t ownSize, const std::string& downloads = kDownloads) {
    Info r;
    Json j;
    if (!JsonReader(json).Read(j) || j.kind != Json::kArr) return r;
    r.ok = true;
    struct Rel { std::vector<int> v; const Json* j; const Json* asset; };
    std::vector<Rel> list;
    const std::vector<int> me = Numbers(mine);
    for (const Json& rel : j.arr) {
        if (rel["draft"].b || rel["prerelease"].b) continue;
        Rel x{Numbers(rel["tag_name"].s), &rel, nullptr};
        if (x.v.empty()) continue;
        for (const Json& a : rel["assets"].arr) {
            const std::string& n = a["name"].s;
            const bool exe = n.size() > 4 && n.compare(n.size() - 4, 4, ".exe") == 0;
            const bool ours = windows ? exe && n.compare(0, 14, "MvC2PartySetup") == 0 : !exe && n == "MvC2PartySetup-SteamDeck";
            const uint64_t size = strtoull(a["size"].s.c_str(), nullptr, 10);
            if (!ours || a["browser_download_url"].s.compare(0, downloads.size(), downloads) != 0) continue;
            if (size == ownSize) { r.newer = false; if (Compare(x.v, me) > 0) return r; }
            x.asset = &a;
        }
        if (Compare(x.v, me) > 0) list.push_back(x);
    }
    std::stable_sort(list.begin(), list.end(), [](const Rel& a, const Rel& b) { return Compare(a.v, b.v) > 0; });
    const Rel* pick = nullptr;
    for (const Rel& x : list) if (x.asset) { pick = &x; break; }
    if (!pick) return r;
    r.newer = true;
    r.version = Show(pick->v);
    r.file = (*pick->asset)["name"].s;
    r.url = (*pick->asset)["browser_download_url"].s;
    r.size = strtoull((*pick->asset)["size"].s.c_str(), nullptr, 10);
    const std::string& d = (*pick->asset)["digest"].s;
    if (d.compare(0, 7, "sha256:") == 0 && d.size() == 71) r.sha256 = d.substr(7);
    for (const Rel& x : list) {   // every version the player missed, newest first
        if (Compare(x.v, pick->v) > 0) continue;
        std::string title = (*x.j)["name"].s;
        const size_t s = title.find_first_not_of(' ');
        title = s == std::string::npos ? "Version " + Show(x.v) : title.substr(s);
        if (title.find(Show(x.v)) == std::string::npos) title = Show(x.v) + " - " + title;
        const std::string body = Plain((*x.j)["body"].s);
        r.notes += (r.notes.empty() ? "" : "\n\n") + title + "\n\n" + (body.empty() ? "(no notes)" : body);
    }
    return r;
}

// ---- SHA-256: the downloaded file must be exactly the one on GitHub
class Sha256 {
public:
    void Add(const void* data, size_t n) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        len_ += n;
        while (n) {
            const size_t k = (std::min)(n, sizeof(buf_) - fill_);
            memcpy(buf_ + fill_, p, k);
            fill_ += k; p += k; n -= k;
            if (fill_ == 64) { Block(buf_); fill_ = 0; }
        }
    }
    std::string Hex() {   // (ends it)
        const uint64_t bits = len_ * 8;
        const uint8_t one = 0x80, zero = 0;
        Add(&one, 1);
        while (fill_ != 56) Add(&zero, 1);
        uint8_t b[8];
        for (int i = 0; i < 8; i++) b[i] = uint8_t(bits >> (56 - 8 * i));
        Add(b, 8);
        std::string s;
        for (uint32_t v : h_) for (int i = 28; i >= 0; i -= 4) s += "0123456789abcdef"[(v >> i) & 15];
        return s;
    }
private:
    uint32_t h_[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t buf_[64] = {};
    size_t fill_ = 0;
    uint64_t len_ = 0;
    static uint32_t R(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void Block(const uint8_t* p) {
        static const uint32_t K[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64], v[8];
        for (int i = 0; i < 16; i++) w[i] = uint32_t(p[i * 4]) << 24 | uint32_t(p[i * 4 + 1]) << 16 | uint32_t(p[i * 4 + 2]) << 8 | p[i * 4 + 3];
        for (int i = 16; i < 64; i++) w[i] = w[i - 16] + (R(w[i - 15], 7) ^ R(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7] + (R(w[i - 2], 17) ^ R(w[i - 2], 19) ^ (w[i - 2] >> 10));
        memcpy(v, h_, sizeof(v));
        for (int i = 0; i < 64; i++) {
            const uint32_t t1 = v[7] + (R(v[4], 6) ^ R(v[4], 11) ^ R(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
            const uint32_t t2 = (R(v[0], 2) ^ R(v[0], 13) ^ R(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            memmove(v + 1, v, 28);
            v[4] += t1;
            v[0] = t1 + t2;
        }
        for (int i = 0; i < 8; i++) h_[i] += v[i];
    }
};

}  // namespace update
