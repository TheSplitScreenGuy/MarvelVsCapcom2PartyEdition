// The 8-tile Select Game menu made on the player's PC (2026-12-19, capcom-audit fix 2): the installers carry a patch
// ("MVC2MNP1", made by src\tools\menupatch.py, whose apply() is the reference for this) instead of the game's own
// menu.arc. The patch adds two entries to the player's own archive: the 8-tile layout (a delta against their
// game_select_2, written uncompressed: zlib stored blocks) and our Party tile picture. Everything else is copied as it is.
// The game's own file is kept as menu.arc.orig (uninstall puts it back); a re-install patches menu.arc.orig again.
// Shared by installer.cpp and installer_linux.cpp (after rebuild.h).
// (2026-12-20) The Party tile is made here too (patch entry kind 2, MakeTile): the player's own MvC2 box art
// (gSel_Jacket05_BM), tinted with six diagonal rainbow bands, with our "Party Edition" text (shipped as a 512 x 512
// overlay) over it. Reference: src\tools\partytile.py generated(). If the box art can't be read or doesn't decode to
// the picture the patch was made from (crc), the placeholder tile shipped in the patch goes in instead.
#pragma once
#include <cmath>
#include "rebuild.h"
#include "bc7.h"

namespace menupatch {
using rebuild::Bytes;

// ---- the Party tile from the box art (partytile.py tint / over / box_mips / tex_from_levels)
inline bool MakeTile(const Bytes& jtex, uint32_t wantCrc, const Bytes& ov, Bytes& tex) {
    const int S = 512;
    if (jtex.size() < 24 || memcmp(jtex.data(), "TEX\0", 4) != 0 || rebuild::At<uint32_t>(&jtex[12]) != 0x13601) return false;
    const uint32_t hw = rebuild::At<uint32_t>(&jtex[8]);
    if ((hw >> 6 & 0x1FFF) != uint32_t(S) || (hw >> 19 & 0x1FFF) != uint32_t(S)) return false;
    const uint64_t off = rebuild::At<uint64_t>(&jtex[16]);
    if (off > jtex.size() || jtex.size() - off < uint64_t(S) * S || ov.size() != size_t(S) * S * 4) return false;
    std::vector<uint8_t> img;
    bc7::Decode(&jtex[size_t(off)], S, S, img);
    if (rebuild::Crc32(img.data(), img.size()) != wantCrc) return false;
    static const double kBand[6][3] = {{1.0, 0.16, 0.30}, {0.95, 0.2, 1.0}, {0.20, 0.45, 1.0},
                                       {0.1, 0.9, 1.0}, {0.15, 1.0, 0.45}, {1.0, 0.85, 0.15}};
    const double soft = 0.45, strength = 0.85;
    for (int y = 0; y < S; y++)
        for (int x = 0; x < S; x++) {
            uint8_t* p = &img[(size_t(y) * S + x) * 4];
            const double r = p[0] / 255.0, g = p[1] / 255.0, b = p[2] / 255.0;
            double l = r * 0.299 + g * 0.587 + b * 0.114;
            l = (l - 0.08) / 0.85; l = l < 0 ? 0 : l > 1 ? 1 : l;
            const double t = (x - y * 0.6) / S * 0.75 + 0.3;
            const double xb = (t - std::floor(t)) * 6;
            const int i = int(std::floor(xb)) % 6, j = (i + 1) % 6;
            double w = (xb - std::floor(xb) - (1 - soft)) / soft; w = w < 0 ? 0 : w > 1 ? 1 : w;
            const double l22 = std::pow(l, 2.2);
            const double src[3] = {r, g, b};
            for (int c = 0; c < 3; c++) {
                const double col = kBand[i][c] * (1 - w) + kBand[j][c] * w;
                double o = (l * col * 1.25 + l22 * 0.25) * strength + src[c] * (1 - strength);
                o = o < 0 ? 0 : o > 1 ? 1 : o;
                p[c] = uint8_t(o * 255);   // truncated, as the approved preview was
            }
            const uint8_t* q = &ov[(size_t(y) * S + x) * 4];   // our text over it
            const int a = q[3];
            for (int c = 0; c < 3; c++) p[c] = uint8_t((q[c] * a + p[c] * (255 - a) + 127) / 255);
            if (q[3] > p[3]) p[3] = q[3];
        }
    // 9 levels 512 .. 2 (2 x 2 averages), BC7 mode 6; the 2 x 2 level padded to 4 x 4 with its edge pixels
    std::vector<std::vector<uint8_t>> blocks;
    std::vector<uint8_t> lv = img, nx, enc;
    for (int s = S; blocks.size() < 9; s /= 2) {
        if (s >= 4) bc7::Encode6(lv.data(), s, s, enc);
        else {
            std::vector<uint8_t> pad(64);
            for (int y = 0; y < 4; y++)
                for (int x = 0; x < 4; x++) memcpy(&pad[(y * 4 + x) * 4], &lv[((y < s ? y : s - 1) * s + (x < s ? x : s - 1)) * 4], 4);
            bc7::Encode6(pad.data(), 4, 4, enc);
        }
        blocks.push_back(enc);
        if (s < 2) break;
        const int h = s / 2;
        nx.assign(size_t(h) * h * 4, 0);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < h; x++)
                for (int c = 0; c < 4; c++) {
                    auto at = [&](int yy, int xx) { return int(lv[(size_t(yy) * s + xx) * 4 + c]); };
                    nx[(size_t(y) * h + x) * 4 + c] = uint8_t((at(2 * y, 2 * x) + at(2 * y + 1, 2 * x) + at(2 * y, 2 * x + 1) + at(2 * y + 1, 2 * x + 1) + 2) / 4);
                }
        lv.swap(nx);
    }
    const uint32_t mips = uint32_t(blocks.size());
    const uint32_t head[4] = {0x00584554u /* "TEX\0" */, 0x200090A3u, mips | uint32_t(S) << 6 | uint32_t(S) << 19 | 1u << 28, 0x13601u};
    tex.assign(16 + 8 * mips, 0);
    memcpy(tex.data(), head, 16);
    uint64_t o = tex.size();
    for (uint32_t k = 0; k < mips; k++) { memcpy(&tex[16 + 8 * k], &o, 8); o += blocks[k].size(); }
    for (const auto& b : blocks) tex.insert(tex.end(), b.begin(), b.end());
    return true;
}

inline bool ReadAll(const std::wstring& path, Bytes& out) {
    out.clear();
#if !MVC2_WIN
    FILE* f = fopen(rebuild::SysPath(path).c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    const long long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || sz > (1ll << 30)) { fclose(f); return false; }
    out.resize(size_t(sz));
    const bool ok = fread(out.data(), 1, out.size(), f) == out.size();
    fclose(f);
    return ok;
#else
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(f, &sz);
    if (sz.QuadPart < 0 || sz.QuadPart > (1ll << 30)) { CloseHandle(f); return false; }
    out.resize(size_t(sz.QuadPart));
    DWORD got = 0;
    const bool ok = out.empty() || (ReadFile(f, out.data(), DWORD(out.size()), &got, nullptr) && got == out.size());
    CloseHandle(f);
    return ok;
#endif
}
inline bool Replace(const std::wstring& from, const std::wstring& to) {
#if !MVC2_WIN
    const std::string f = rebuild::SysPath(from), t = rebuild::SysPath(to);
    if (rename(f.c_str(), t.c_str()) == 0) return true;
    remove(t.c_str());   // (rename over a file fails on some file systems, and in the Windows test build)
    return rename(f.c_str(), t.c_str()) == 0;
#else
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#endif
}
inline void Remove(const std::wstring& p) {
#if !MVC2_WIN
    remove(rebuild::SysPath(p).c_str());
#else
    DeleteFileW(p.c_str());
#endif
}

// "MVC2MNP2" (2026-12-20): + size and crc32 of the 8-tile menu.arc the installers shipped whole before 2026-12-19
// (the "old Party menu"). A player who installed one of those has it as menu.arc and no original to patch, so the
// patch is applied to it instead: entries it already has are replaced in place (the tile), nothing else changes.
struct Header { uint32_t size = 0, crc = 0, oldSize = 0, oldCrc = 0; };
inline bool ReadHeader(const Bytes& patch, Header& h) {
    if (patch.size() < 28 || memcmp(patch.data(), "MVC2MNP2", 8) != 0) return false;
    h.size = rebuild::At<uint32_t>(&patch[8]);
    h.crc = rebuild::At<uint32_t>(&patch[12]);
    h.oldSize = rebuild::At<uint32_t>(&patch[16]);
    h.oldCrc = rebuild::At<uint32_t>(&patch[20]);
    return true;
}
inline bool Matches(const Bytes& arc, const Header& h) { return arc.size() == h.size && rebuild::Crc32(arc.data(), arc.size()) == h.crc; }
inline bool MatchesOld(const Bytes& arc, const Header& h) { return h.oldSize && arc.size() == h.oldSize && rebuild::Crc32(arc.data(), arc.size()) == h.oldCrc; }

struct Entry { std::string name; uint32_t type = 0, flags = 0, size = 0; const uint8_t* comp = nullptr; size_t clen = 0; Bytes own; };

// zlib with stored blocks (no compression: the installer has no deflate; the game reads it like any other entry)
inline void StoredZlib(const Bytes& raw, Bytes& out) {
    out.clear();
    out.reserve(raw.size() + raw.size() / 65535 * 5 + 16);
    out.push_back(0x78); out.push_back(0x01);
    size_t k = 0;
    do {
        const size_t n = std::min<size_t>(65535, raw.size() - k);
        const bool last = k + n >= raw.size();
        out.push_back(last ? 1 : 0);
        out.push_back(uint8_t(n)); out.push_back(uint8_t(n >> 8));
        out.push_back(uint8_t(~n)); out.push_back(uint8_t((~n) >> 8));
        out.insert(out.end(), raw.begin() + ptrdiff_t(k), raw.begin() + ptrdiff_t(k + n));
        k += n;
    } while (k < raw.size());
    uint32_t a = 1, b = 0;
    for (uint8_t c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    const uint32_t ad = b << 16 | a;
    for (int s = 24; s >= 0; s -= 8) out.push_back(uint8_t(ad >> s));
}

// The new menu.arc from the original archive + the patch; "" = fine, else why not.
inline std::string Apply(const Bytes& arc, const Bytes& patch, Bytes& out) {
    Header h;
    if (!ReadHeader(patch, h)) return "the menu patch in this installer is damaged";
    const bool upgrade = !Matches(arc, h) && MatchesOld(arc, h);
    if (!Matches(arc, h) && !upgrade) return "the game's menu.arc isn't the version the mod was made for (game updated?)";
    if (arc.size() < 8 || memcmp(arc.data(), "ARC\0", 4) != 0) return "menu.arc couldn't be read";
    const uint16_t ver = rebuild::At<uint16_t>(&arc[4]), n = rebuild::At<uint16_t>(&arc[6]);
    if (8 + size_t(n) * 80 > arc.size()) return "menu.arc couldn't be read";
    std::vector<Entry> ents(n);
    size_t first = SIZE_MAX;
    for (size_t i = 0; i < n; i++) {
        const uint8_t* e = &arc[8 + i * 80];
        Entry& x = ents[i];
        x.name.assign(reinterpret_cast<const char*>(e), strnlen(reinterpret_cast<const char*>(e), 64));
        x.type = rebuild::At<uint32_t>(e + 64);
        x.clen = rebuild::At<uint32_t>(e + 68);
        const uint32_t ds = rebuild::At<uint32_t>(e + 72);
        x.flags = ds & 0xFF000000u; x.size = ds & 0xFFFFFFu;
        const size_t off = rebuild::At<uint32_t>(e + 76);
        if (off > arc.size() || x.clen > arc.size() - off) return "menu.arc couldn't be read";
        x.comp = &arc[off];
        first = (std::min)(first, off);
    }
    rebuild::Cur c{patch.data() + 24, patch.size() - 24};
    auto name = [&]() { const uint16_t l = c.Get<uint16_t>(); const uint8_t* p = c.Take(l); return p ? std::string(reinterpret_cast<const char*>(p), l) : std::string(); };
    const uint32_t adds = c.Get<uint32_t>();
    for (uint32_t a = 0; a < adds && c.ok; a++) {
        Entry x;
        x.name = name();
        const std::string after = name();
        x.type = c.Get<uint32_t>(); x.flags = c.Get<uint32_t>(); x.size = c.Get<uint32_t>();
        const uint8_t kind = c.Get<uint8_t>();
        if (x.name.empty() || x.name.size() >= 64) return "the menu patch in this installer is damaged";
        if (kind == 0) {
            const uint32_t l = c.Get<uint32_t>();
            const uint8_t* p = c.Take(l);
            if (!p) break;
            x.own.assign(p, p + l);
        } else if (kind == 1) {
            const std::string src = name();
            const uint32_t scrc = c.Get<uint32_t>(), ops = c.Get<uint32_t>();
            auto it = std::find_if(ents.begin(), ents.end(), [&](const Entry& e) { return e.name == src; });
            if (it == ents.end()) return "menu.arc has no " + src;
            Bytes s, raw;
            if (!rebuild::Inflate(it->comp, it->clen, s, it->size) || rebuild::Crc32(s.data(), s.size()) != scrc)
                return "menu.arc's " + src + " isn't the one the mod was made for";
            raw.reserve(x.size);
            for (uint32_t k = 0; k < ops && c.ok; k++) {
                const uint8_t t = c.Get<uint8_t>();
                if (t == 0) {
                    const uint32_t o = c.Get<uint32_t>(), l = c.Get<uint32_t>();
                    if (o > s.size() || l > s.size() - o) return "the menu patch in this installer is damaged";
                    raw.insert(raw.end(), s.begin() + ptrdiff_t(o), s.begin() + ptrdiff_t(o + l));
                } else {
                    const uint32_t l = c.Get<uint32_t>();
                    const uint8_t* p = c.Take(l);
                    if (!p) break;
                    raw.insert(raw.end(), p, p + l);
                }
            }
            if (!c.ok || raw.size() != x.size) return "the menu patch in this installer is damaged";
            StoredZlib(raw, x.own);
        } else if (kind == 2) {   // (2026-12-20) the Party tile made from the player's box art; else the placeholder
            const std::string src = name();
            const uint32_t scrc = c.Get<uint32_t>();
            const uint32_t ol = c.Get<uint32_t>();
            const uint8_t* op = c.Take(ol);
            const uint32_t fl = c.Get<uint32_t>();
            const uint8_t* fp = c.Take(fl);
            if (!op || !fp) break;
            x.own.assign(fp, fp + fl);
            auto it = std::find_if(ents.begin(), ents.end(), [&](const Entry& e) { return e.name == src; });
            Bytes j, ov, tex;
            if (it != ents.end() && rebuild::Inflate(it->comp, it->clen, j, it->size) && rebuild::Inflate(op, ol, ov, 512 * 512 * 4) &&
                MakeTile(j, scrc, ov, tex) && tex.size() == x.size)
                StoredZlib(tex, x.own);
        } else return "the menu patch in this installer is damaged";
        x.comp = x.own.data(); x.clen = x.own.size();
        auto have = std::find_if(ents.begin(), ents.end(), [&](const Entry& e) { return e.name == x.name; });
        if (have != ents.end()) {   // the old Party menu already has it: replace it where it is
            if (!upgrade) return "menu.arc already has " + x.name;
            *have = std::move(x);
            have->comp = have->own.data(); have->clen = have->own.size();
        } else if (after.empty()) ents.push_back(std::move(x));
        else {
            auto it = std::find_if(ents.begin(), ents.end(), [&](const Entry& e) { return e.name == after; });
            if (it == ents.end()) return "menu.arc has no " + after;
            ents.insert(it + 1, std::move(x));
        }
    }
    if (!c.ok || c.left) return "the menu patch in this installer is damaged";
    // arcpack.write(): the header, then the entries' data in order from the first data offset of the original
    // (rounded up to 0x8000 if the bigger header no longer fits and the original was aligned so)
    const size_t hdrEnd = 8 + ents.size() * 80;
    size_t off = first % 0x8000 == 0 ? (std::max)(first, (hdrEnd + 0x7FFF) / 0x8000 * 0x8000) : (std::max)(first, hdrEnd);
    size_t total = off;
    for (const Entry& e : ents) total += e.clen;
    out.assign(off, 0);
    out.reserve(total);
    memcpy(out.data(), "ARC\0", 4);
    const uint16_t cnt = uint16_t(ents.size());
    memcpy(&out[4], &ver, 2); memcpy(&out[6], &cnt, 2);
    for (size_t i = 0; i < ents.size(); i++) {
        const Entry& e = ents[i];
        uint8_t* h8 = &out[8 + i * 80];
        memcpy(h8, e.name.data(), e.name.size());
        const uint32_t v[4] = {e.type, uint32_t(e.clen), e.size | e.flags, uint32_t(out.size())};
        memcpy(h8 + 64, v, 16);
        out.insert(out.end(), e.comp, e.comp + e.clen);
    }
    return "";
}

// The installer's step. 1 = the 8-tile menu is in, 2 = the old Party menu updated (no original to keep),
// 0 = skipped (why says why), -1 = failed (why).
// arc = <game>\nativeDX11x64\arc\pc\menu.arc. Source: menu.arc.orig if it's the game's original (a re-install), else
// menu.arc if it is (it's backed up as menu.arc.orig first), else menu.arc if it's the old Party menu (2026-12-20).
inline int Install(const std::wstring& arc, const Bytes& patch, std::string& why) {
    Header h;
    if (!ReadHeader(patch, h)) { why = "the menu patch in this installer is damaged"; return -1; }
    const std::wstring orig = arc + L".orig", tmp = arc + L".partytmp";
    Bytes src, out;
    const bool haveOrig = ReadAll(orig, src);
    if (haveOrig && !Matches(src, h)) { why = "menu.arc.orig isn't the game's original menu (game updated?): the menu was left as it is"; return 0; }
    bool upgrade = false;
    if (!haveOrig) {
        if (!ReadAll(arc, src)) { why = "menu.arc isn't there (is the game fully installed?)"; return 0; }
        upgrade = !Matches(src, h) && MatchesOld(src, h);
        if (!Matches(src, h) && !upgrade) { why = "the game's menu.arc isn't the version the mod was made for (game updated?)"; return 0; }
        if (!upgrade && !rebuild::WriteFileAll(orig, src.data(), src.size())) { why = "couldn't back up menu.arc: the menu was left as it is"; return -1; }
    }
    why = Apply(src, patch, out);
    if (!why.empty()) return -1;
    if (!rebuild::WriteFileAll(tmp, out.data(), out.size()) || !Replace(tmp, arc)) { Remove(tmp); why = "couldn't write menu.arc"; return -1; }
    return upgrade ? 2 : 1;
}

// ---- uninstalling (release audit 2026-12-28): only what is ours may go
inline bool Holds(const Bytes& d, const char* text, bool wide) {
    std::string t;
    for (const char* p = text; *p; p++) { t.push_back(*p); if (wide) t.push_back(0); }
    return std::search(d.begin(), d.end(), t.begin(), t.end(), [](uint8_t a, char b) { return a == uint8_t(b); }) != d.end();
}
// Is this DLL / exe in the game folder the mod's? (another mod may use the same file names)
inline bool OurFile(const std::wstring& path) {
    Bytes d;
    if (!ReadAll(path, d)) return false;
    return Holds(d, "party_stages", true) || Holds(d, "early.log", true) || Holds(d, "padprobe", false);
}
// Is menu.arc the one with our tile? (a game update or Steam's "verify" puts a new one there: menu.arc.orig is out of date then)
inline bool OurMenu(const std::wstring& arc) {
    Bytes d;
    if (!ReadAll(arc, d) || d.size() < 8 || memcmp(d.data(), "ARC\0", 4) != 0) return false;
    const size_t n = rebuild::At<uint16_t>(&d[6]);
    if (8 + n * 80 > d.size()) return false;
    for (size_t i = 0; i < n; i++) {
        const char* e = reinterpret_cast<const char*>(&d[8 + i * 80]);
        if (std::string(e, strnlen(e, 64)) == "ui\\1_menu\\13_gameSelect\\tex\\gSel_Jacket20_BM") return true;
    }
    return false;
}

}  // namespace menupatch
