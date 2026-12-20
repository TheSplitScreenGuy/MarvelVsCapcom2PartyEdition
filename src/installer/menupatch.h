// The 8-tile Select Game menu made on the player's PC (2026-12-19, capcom-audit fix 2): the installers carry a patch
// ("MVC2MNP1", made by src\tools\menupatch.py, whose apply() is the reference for this) instead of the game's own
// menu.arc. The patch adds two entries to the player's own archive: the 8-tile layout (a delta against their
// game_select_2, written uncompressed: zlib stored blocks) and our Party tile picture. Everything else is copied as it is.
// The game's own file is kept as menu.arc.orig (uninstall puts it back); a re-install patches menu.arc.orig again.
// Shared by installer.cpp and installer_linux.cpp (after rebuild.h).
#pragma once
#include "rebuild.h"

namespace menupatch {
using rebuild::Bytes;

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

struct Header { uint32_t size = 0, crc = 0; };
inline bool ReadHeader(const Bytes& patch, Header& h) {
    if (patch.size() < 20 || memcmp(patch.data(), "MVC2MNP1", 8) != 0) return false;
    h.size = rebuild::At<uint32_t>(&patch[8]);
    h.crc = rebuild::At<uint32_t>(&patch[12]);
    return true;
}
inline bool Matches(const Bytes& arc, const Header& h) { return arc.size() == h.size && rebuild::Crc32(arc.data(), arc.size()) == h.crc; }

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
    if (!Matches(arc, h)) return "the game's menu.arc isn't the version the mod was made for (game updated?)";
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
    rebuild::Cur c{patch.data() + 16, patch.size() - 16};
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
        } else return "the menu patch in this installer is damaged";
        x.comp = x.own.data(); x.clen = x.own.size();
        if (after.empty()) ents.push_back(std::move(x));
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

// The installer's step. 1 = the 8-tile menu is in, 0 = skipped (why says why), -1 = failed (why).
// arc = <game>\nativeDX11x64\arc\pc\menu.arc. Source: menu.arc.orig if it's the game's original (a re-install), else
// menu.arc if it is (it's backed up as menu.arc.orig first).
inline int Install(const std::wstring& arc, const Bytes& patch, std::string& why) {
    Header h;
    if (!ReadHeader(patch, h)) { why = "the menu patch in this installer is damaged"; return -1; }
    const std::wstring orig = arc + L".orig", tmp = arc + L".partytmp";
    Bytes src, out;
    const bool haveOrig = ReadAll(orig, src);
    if (haveOrig && !Matches(src, h)) { why = "menu.arc.orig isn't the game's original menu (game updated?): the menu was left as it is"; return 0; }
    if (!haveOrig) {
        if (!ReadAll(arc, src)) { why = "menu.arc isn't there (is the game fully installed?)"; return 0; }
        if (!Matches(src, h)) { why = "the game's menu.arc isn't the version the mod was made for (game updated?)"; return 0; }
        if (!rebuild::WriteFileAll(orig, src.data(), src.size())) { why = "couldn't back up menu.arc: the menu was left as it is"; return -1; }
    }
    why = Apply(src, patch, out);
    if (!why.empty()) return -1;
    if (!rebuild::WriteFileAll(tmp, out.data(), out.size()) || !Replace(tmp, arc)) { Remove(tmp); why = "couldn't write menu.arc"; return -1; }
    return 1;
}

}  // namespace menupatch
