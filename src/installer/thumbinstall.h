// The stage selector's pictures, made on the player's PC (2026-12-19, capcom-audit fix 3). The recipes no longer carry
// thumb.png / thumb_plat.png / thumb_noplat.png (they were screenshots of game art), and the installers no longer carry
// party_stages\stage_XX.bmp (screenshots of the game's own 17 stages). After a stage is rebuilt, thumbrender.h draws its
// pictures from the rebuilt files, the way the editor's csThumbNow does. A decoded MvC2 stage (decoded-*, stage.json
// "base" = the game's stage id) also gives the built-in stage's picture, stage_XX.bmp (256 x 144, 24-bit, bottom-up,
// as stageui.cpp LoadBmp reads it). Shared by installer.cpp and installer_linux.cpp (after rebuild.h).
#pragma once
#include "rebuild.h"
#include "thumbrender.h"
#include <cstdlib>
#include <cstring>

namespace thumbinstall {
using rebuild::Bytes;

#if MVC2_WIN
inline IWICImagingFactory* Wic() {   // (COM is started by the installer; the factory is kept for the whole run)
    static IWICImagingFactory* f = [] {
        IWICImagingFactory* w = nullptr;
        return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&w))) ? w : nullptr;
    }();
    return f;
}
#else
inline IWICImagingFactory* Wic() { return nullptr; }
#endif

// stage.json's "base" of a decoded MvC2 stage (-1 if none): a plain text search, the file is our own.
inline int StageBase(const std::wstring& dir) {
    Bytes js;
#if MVC2_WIN
    HANDLE h = CreateFileW((dir + L"\\stage.json").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    js.resize(size_t(sz.QuadPart));
    DWORD got = 0;
    const bool ok = sz.QuadPart < (64 << 20) && ReadFile(h, js.data(), DWORD(js.size()), &got, nullptr) && got == js.size();
    CloseHandle(h);
    if (!ok) return -1;
#else
    FILE* f = fopen(rebuild::SysPath(dir + L"\\stage.json").c_str(), "rb");
    if (!f) return -1;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) js.insert(js.end(), buf, buf + n);
    fclose(f);
#endif
    js.push_back(0);
    const char* p = strstr(reinterpret_cast<const char*>(js.data()), "\"base\"");
    if (!p) return -1;
    p += 6;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ':') p++;
    if (*p < '0' || *p > '9') return -1;
    const long v = strtol(p, nullptr, 10);
    return v >= 0 && v < 0x20 ? int(v) : -1;
}

inline bool WriteBmp(const std::wstring& path, const std::vector<uint8_t>& rgba, int w, int h) {
    const uint32_t row = uint32_t(w) * 3, img = row * uint32_t(h), size = 54 + img;
    Bytes b(size, 0);
    auto u32 = [&](size_t at, uint32_t v) { for (int k = 0; k < 4; k++) b[at + size_t(k)] = uint8_t(v >> (8 * k)); };
    b[0] = 'B'; b[1] = 'M';
    u32(2, size); u32(10, 54); u32(14, 40); u32(18, uint32_t(w)); u32(22, uint32_t(h));
    b[26] = 1; b[28] = 24;
    u32(34, img); u32(38, 2835); u32(42, 2835);
    for (int y = 0; y < h; y++) {   // bottom-up rows of B,G,R
        const uint8_t* s = rgba.data() + size_t(h - 1 - y) * size_t(w) * 4;
        uint8_t* d = b.data() + 54 + size_t(y) * row;
        for (int x = 0; x < w; x++) { d[x * 3] = s[x * 4 + 2]; d[x * 3 + 1] = s[x * 4 + 1]; d[x * 3 + 2] = s[x * 4]; }
    }
    return rebuild::WriteFileAll(path, b.data(), b.size());
}

// Draws and writes the pictures of the stage in <game>\party_stages\custom\<stage>. Returns how many files were written
// (0 = none: why says why).
inline int Make(const std::wstring& game, const std::wstring& stage, std::string& why) {
    const std::wstring dir = game + L"\\party_stages\\custom\\" + stage;
    static const wchar_t* kName[3] = {L"thumb.png", L"thumb_plat.png", L"thumb_noplat.png"};
    int written = 0;
    const bool plat = thumbrender::HasPlatforms(dir);
    for (int mode = 0; mode < (plat ? 3 : 1); mode++) {
        std::vector<uint8_t> px;
        if (!thumbrender::Render(dir, mode, px, why) || px.size() != size_t(256) * 144 * 4) {
            if (why.empty()) why = "the picture couldn't be drawn";
            return written;
        }
        if (mode == 0 && stage.compare(0, 8, L"decoded-") == 0) {   // the built-in stage's picture too
            const int base = StageBase(dir);
            if (base >= 0) {
                wchar_t nm[32];
#if MVC2_WIN
                swprintf_s(nm, L"\\party_stages\\stage_%02X.bmp", base);
#else
                swprintf(nm, 32, L"\\party_stages\\stage_%02X.bmp", base);
#endif
                if (WriteBmp(game + nm, px, 256, 144)) written++;
            }
        }
        Bytes bgra(px.size());
        for (size_t i = 0; i < px.size(); i += 4) { bgra[i] = px[i + 2]; bgra[i + 1] = px[i + 1]; bgra[i + 2] = px[i]; bgra[i + 3] = 255; }
#if MVC2_WIN
        if (!Wic()) { why = "Windows' picture writer isn't available"; return written; }
#endif
        if (!rebuild::WritePng(Wic(), dir + L"\\" + kName[mode], 256, 144, bgra)) { why = "couldn't write the picture"; return written; }
        written++;
    }
    // the floor panel's pictures of a floor-break stage (2026-12-21): thumb_floor2.png .. (thumbrender::FloorPictures), with a stage that
    // has platforms also _plat / _noplat (the selector's PLATFORMS ON / OFF, as thumb_plat / thumb_noplat)
    const int floors = thumbrender::FloorPictures(dir);
    for (int fl = 1; fl <= floors; fl++)
        for (int v = 0; v < (plat ? 3 : 1); v++) {
            std::vector<uint8_t> px;
            if (!thumbrender::Render(dir, 3 + (fl - 1) * 3 + v, px, why) || px.size() != size_t(256) * 144 * 4) { if (why.empty()) why = "a floor picture couldn't be drawn"; return written; }
            Bytes bgra(px.size());
            for (size_t i = 0; i < px.size(); i += 4) { bgra[i] = px[i + 2]; bgra[i + 1] = px[i + 1]; bgra[i + 2] = px[i]; bgra[i + 3] = 255; }
            wchar_t nm[48];
            static const wchar_t* kSuf[3] = {L"", L"_plat", L"_noplat"};
#if MVC2_WIN
            swprintf_s(nm, L"\\thumb_floor%d%s.png", fl + 1, kSuf[v]);
#else
            swprintf(nm, 48, L"\\thumb_floor%d%ls.png", fl + 1, kSuf[v]);   // (as kName above: rebuild::WritePng takes the same path on both)
#endif
            if (!rebuild::WritePng(Wic(), dir + nm, 256, 144, bgra)) { why = "couldn't write a floor picture"; return written; }
            written++;
        }    return written;
}
}  // namespace thumbinstall
