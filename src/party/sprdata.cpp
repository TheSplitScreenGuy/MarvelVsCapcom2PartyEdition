#include "sprdata.h"
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace sprdata {
namespace {

struct File { const uint8_t* p = nullptr; uint32_t size = 0; };

// Reads a file entry from the game's file table (SEH-guarded: the table only exists in MvC2).
File GetFile(int id) {
    File f;
    __try {
        uintptr_t gfx = *reinterpret_cast<uintptr_t*>(0x142EF0AB0);
        if (!gfx) return f;
        uintptr_t base = *reinterpret_cast<uintptr_t*>(gfx);
        if (!base) return f;
        const uint32_t* e = reinterpret_cast<const uint32_t*>(base + 8 + uintptr_t(id) * 8);
        f.p = reinterpret_cast<const uint8_t*>(base + e[0]);
        f.size = e[1];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        f = File{};
    }
    return f;
}

uint32_t U32(const File& f, uint32_t o) { uint32_t v = 0; if (o + 4 <= f.size) memcpy(&v, f.p + o, 4); return v; }
uint16_t U16(const File& f, uint32_t o) { uint16_t v = 0; if (o + 2 <= f.size) memcpy(&v, f.p + o, 2); return v; }

// Tile order tables in the exe (pairs x, y in tile units): wide parts [rows], tall parts [cols].
const uint8_t* TileOrder(bool wide, int n) {
    __try {
        uintptr_t tbl = wide ? 0x140A75020 : 0x140A75130;
        return *reinterpret_cast<const uint8_t**>(tbl + uintptr_t(n) * 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

int Twiddle(int x, int y, int size) {
    int r = 0;
    for (int b = 0; (1 << b) < size; b++) r |= ((y >> b) & 1) << (2 * b) | ((x >> b) & 1) << (2 * b + 1);
    return r;
}

// LZ used for sprite graphics (FUN_140614210).
void Lz(const uint8_t* s, uint32_t avail, uint8_t* o, uint32_t outLen) {
    uint32_t si = 0, di = 0;
    int flags = 0, bit = 0;
    while (di < outLen && si < avail) {
        if (bit == 0) { flags = static_cast<int8_t>(s[si++]); bit = 0x80; if (si >= avail) break; }
        uint8_t b = s[si++];
        if ((flags & bit) == 0) {
            o[di++] = b;
        } else {
            int p = int(di) - ((b >> 4) + 1);
            int n = b & 0xF;
            if (p < 0) p = 0;
            o[di++] = o[p++];
            do { if (di >= outLen) break; o[di++] = o[p++]; } while (n-- != 0);
        }
        bit >>= 1;
    }
}

std::vector<uint8_t> g_buf;   // decompression scratch

}  // namespace

bool GetAnim(int ch, int group, int anim, std::vector<Step>* steps, bool* loops) {
    steps->clear();
    *loops = false;
    if (ch < 0 || ch > 0x3A) return false;
    File a = GetFile(0x10C + ch);
    if (!a.p || a.size < 0x400) return false;
    uint32_t set = ch == 0x34 ? 0x200 : 0x100;
    __try {
        uint32_t gl = U32(a, set + group * 4);
        if (!gl || gl >= a.size) return false;
        uint32_t so = U32(a, gl + anim * 4);
        if (!so || so >= a.size) return false;
        uint32_t seen[256]; int ns = 0;
        uint32_t p = so;
        for (int s = 0; s < 200; s++) {
            if (p + 20 > a.size) break;
            for (int i = 0; i < ns; i++) if (seen[i] == p) { *loops = true; return !steps->empty(); }
            if (ns < 256) seen[ns++] = p;
            uint8_t dur = a.p[p + 2], fl = a.p[p + 3];
            uint32_t frame = U32(a, p + 4) & 0x7FFF;
            if (dur) steps->push_back({int(frame), int(dur)});
            p += 20;
            if (fl & 0x80) {
                uint32_t j = U32(a, p);
                if (!j || j >= a.size) break;
                for (int i = 0; i < ns; i++) if (seen[i] == j) { *loops = true; return !steps->empty(); }
                p = j;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return !steps->empty();
}

namespace {
bool CopyFile_(const File& f, uint8_t* dst) {
    __try { memcpy(dst, f.p, f.size); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool CopyBytes(const uint8_t* src, uint8_t* dst, size_t n) {
    __try { memcpy(dst, src, n); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
const char* kNames[0x3B] = {
    "Ryu", "Zangief", "Guile", "Morrigan", "Anakaris", "Strider Hiryu", "Cyclops", "Wolverine", "Psylocke", "Iceman",
    "Rogue", "Captain America", "Spider-Man", "Hulk", "Venom", "Dr. Doom", "Tron Bonne", "Jill", "Hayato", "Ruby Heart",
    "SonSon", "Amingo", "Marrow", "Cable", "Abyss (1)", "Abyss (2)", "Abyss (3)", "Chun-Li", "Mega Man", "Roll",
    "Akuma", "B.B. Hood", "Felicia", "Charlie", "Sakura", "Dan", "Cammy", "Dhalsim", "M. Bison", "Ken",
    "Gambit", "Juggernaut", "Storm", "Sabretooth", "Magneto", "Shuma-Gorath", "War Machine", "Silver Samurai", "Omega Red", "Spiral",
    "Colossus", "Iron Man", "Sentinel", "Blackheart", "Thanos", "Jin", "Captain Commando", "Wolverine (Bone)", "Servbot"};
}  // namespace

bool FileBytes(int id, std::vector<uint8_t>* out) {
    out->clear();
    File f = GetFile(id);
    if (!f.p || f.size == 0 || f.size > 0x400000) return false;
    out->resize(f.size);
    if (!CopyFile_(f, out->data())) { out->clear(); return false; }
    return true;
}

uint32_t FileSize(int id) {
    File f = GetFile(id);
    return f.p ? f.size : 0;
}

bool TileTables(uint8_t out[2 * 8 * 512]) {
    __try {
        for (int t = 0; t < 2; t++)
            for (int i = 0; i < 8; i++) {
                const uint8_t* p = *reinterpret_cast<const uint8_t**>((t ? 0x140A75130 : 0x140A75020) + uintptr_t(i) * 8);
                if (p) memcpy(out + (t * 8 + i) * 512, p, 512);
                else memset(out + (t * 8 + i) * 512, 0, 512);
            }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

const char* CharName(int ch) { return ch >= 0 && ch < 0x3B ? kNames[ch] : "?"; }

bool GetPalette(int ch, int set, int pal, uint32_t out[16]) {
    if (ch < 0 || ch > 0x3A || set < 0 || set >= kColorSets || pal < 0 || pal > 7) return false;
    File d = GetFile(0xD1 + ch);
    if (!d.p || d.size < 0x40) return false;
    __try {
        uint32_t po = U32(d, 8) + (set * 8 + pal) * 32;
        if (po + 32 > d.size) return false;
        for (int c = 0; c < 16; c++) {
            uint16_t v = U16(d, po + c * 2);
            uint32_t a = ((v >> 12) & 0xF) * 17, r = ((v >> 8) & 0xF) * 17, g = ((v >> 4) & 0xF) * 17, b = (v & 0xF) * 17;
            out[c] = (c == 0 ? 0u : (a << 24)) | (r << 16) | (g << 8) | b;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

bool GetPaletteRaw(int ch, int index, uint16_t out[16]) {
    if (ch < 0 || ch > 0x3A || index < 0 || index > 255) return false;
    File d = GetFile(0xD1 + ch);
    if (!d.p || d.size < 0x40) return false;
    __try {
        uint32_t po = U32(d, 8) + index * 32;
        if (po + 32 > d.size) return false;
        memcpy(out, d.p + po, 32);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

int FindTablePalette(int ch, const uint16_t pal[16], int from) {
    if (ch < 0 || ch > 0x3A) return -1;
    // The character's palette table (to the end of its data file) is copied once: it never changes.
    static std::vector<uint16_t> s_tbl[0x3B];
    static bool s_done[0x3B];
    if (!s_done[ch]) {
        File d = GetFile(0xD1 + ch);
        if (!d.p || d.size < 0x40) return -1;   // not loaded yet: try again later
        s_done[ch] = true;
        uint32_t po = 0;
        if (!CopyBytes(d.p + 8, reinterpret_cast<uint8_t*>(&po), 4)) po = 0;   // (guarded read: the table header)
        if (po && po < d.size) {
            size_t n = (d.size - po) / 32;
            s_tbl[ch].resize(n * 16);
            if (!CopyBytes(d.p + po, reinterpret_cast<uint8_t*>(s_tbl[ch].data()), n * 32)) s_tbl[ch].clear();
        }
    }
    const std::vector<uint16_t>& t = s_tbl[ch];
    for (size_t i = size_t(from < 0 ? 0 : from); (i + 1) * 16 <= t.size(); i++)
        if (memcmp(&t[i * 16 + 1], pal + 1, 30) == 0) return int(i);
    return -1;
}

namespace {
bool Render(int ch, int frame, int set, const uint16_t (*pals)[16], const SkinData* skin, gfx::Image* img,
            int w, int h, int ox, int oy);
}

bool RenderFrame(int ch, int frame, int set, gfx::Image* img, int w, int h, int ox, int oy) {
    return Render(ch, frame, set, nullptr, nullptr, img, w, h, ox, oy);
}

bool RenderFrameWith(int ch, int frame, const uint16_t (*pals)[16], gfx::Image* img, int w, int h, int ox, int oy,
                     const SkinData* skin) {
    return Render(ch, frame, 0, pals, skin, img, w, h, ox, oy);
}

int PrecachedFrames(int ch) {
    if (ch < 0 || ch > 0x3A) return 0;
    __try { return *reinterpret_cast<const int16_t*>(0x140A75240 + uintptr_t(ch) * 2); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

uintptr_t GraphicsTable(int ch) {
    if (ch < 0 || ch > 0x3A) return 0;
    File d = GetFile(0xD1 + ch);
    if (!d.p || d.size < 0x40) return 0;
    uint32_t g = U32(d, 0);
    return g < d.size ? reinterpret_cast<uintptr_t>(d.p + g) : 0;
}

namespace {
// Decoded piece geometry (as in Render): tile size T, rows, tile order table.
struct PieceGeo { int uw, uh, pw, ph, bytes, T, rows; const uint8_t* order; };
bool Geo(const uint8_t* rec, PieceGeo* g) {
    g->uw = rec[0] * 8; g->uh = rec[1] * 8; g->pw = rec[2] * 8; g->ph = rec[3] * 8;
    g->bytes = g->pw * g->ph / 2;
    if (g->bytes <= 0 || g->bytes > 0x40000) return false;
    if (g->ph < g->pw) { g->T = g->ph >= 32 ? 32 : g->ph; g->rows = g->ph / g->T; g->order = TileOrder(true, g->ph >= 32 ? g->rows : 1); }
    else { g->T = g->pw >= 32 ? 32 : g->pw; g->rows = g->ph / g->T; g->order = TileOrder(false, g->pw >= 32 ? g->pw / g->T : 1); }
    return g->order && g->T > 0;
}

// Greedy encoder for the sprite LZ (see Lz): flag byte per 8 items, MSB first; a set bit = back
// reference byte (distance - 1) << 4 | (length - 2), distance 1..16, length 2..17 (may overlap).
void LzEncode(const uint8_t* in, size_t n, std::vector<uint8_t>* out) {
    size_t i = 0;
    while (i < n) {
        size_t flagPos = out->size();
        out->push_back(0);
        uint8_t flags = 0;
        for (int bit = 0x80; bit && i < n; bit >>= 1) {
            int bestLen = 0, bestDist = 0;
            for (int dist = 1; dist <= 16 && size_t(dist) <= i; dist++) {
                int len = 0;
                while (len < 17 && i + len < n && in[i + len] == in[i + len - dist]) len++;
                if (len > bestLen) { bestLen = len; bestDist = dist; }
            }
            if (bestLen >= 2) {
                flags |= uint8_t(bit);
                out->push_back(uint8_t((bestDist - 1) << 4 | (bestLen - 2)));
                i += size_t(bestLen);
            } else {
                out->push_back(in[i++]);
            }
        }
        (*out)[flagPos] = flags;
    }
}
}  // namespace

namespace {
// Writes colour c at piece pixel (x, y) of a decompressed piece (x 0..pw-1, y 1..ph, as Render places
// them): inverse of sx = tx*T + inX, y = (rows - ty)*T - inY.
bool PutPixel(std::vector<uint8_t>& raw, const PieceGeo& g, int x, int y, int c) {
    int tileBytes = g.T * g.T / 2, nt = g.bytes / tileBytes;
    int tx = x / g.T, inX = x % g.T;
    int band = (y + g.T - 1) / g.T;            // rows - ty
    int ty = g.rows - band, inY = band * g.T - y;
    int t = -1;
    for (int q = 0; q < nt && q < 256; q++)
        if (g.order[q * 2] == tx && g.order[q * 2 + 1] == ty) { t = q; break; }
    if (t < 0) return false;
    int i = Twiddle(inX, inY, g.T);
    uint8_t& b = raw[size_t(t) * tileBytes + (i >> 1)];
    b = (i & 1) ? uint8_t((b & 0x0F) | c << 4) : uint8_t((b & 0xF0) | c);
    return true;
}

// LZ-encodes raw and checks it decodes back exactly.
bool Encode(const std::vector<uint8_t>& raw, std::vector<uint8_t>* enc) {
    enc->clear();
    LzEncode(raw.data(), raw.size(), enc);
    std::vector<uint8_t> check(raw.size(), 0);
    Lz(enc->data(), uint32_t(enc->size()), check.data(), uint32_t(check.size()));
    return check == raw;
}

void Logf(void (*log)(const char*), const char* fmt, ...) {
    if (!log) return;
    char buf[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    log(buf);
}

// A new 32x32 piece cut from a redrawn frame: its place in the frame and its pixels (one palette row).
struct NewPiece { int frame, cx, cy, row; std::vector<uint8_t> raw; };
}  // namespace

bool BuildSkin(int ch, const std::vector<PieceEdit>& edits, const std::vector<FrameRedraw>& redrawsIn, SkinData* out,
               void (*log)(const char*)) {
    *out = SkinData{};
    if (ch < 0 || ch > 0x3A) return false;
    File d = GetFile(0xD1 + ch);
    if (!d.p || d.size < 0x40) return false;
    uint32_t gt = U32(d, 0), ft = U32(d, 4), pt = U32(d, 8);
    if (gt >= ft || ft > d.size) return false;
    uint32_t fend = (pt > ft && pt <= d.size) ? pt : d.size;   // frame block = [frame table, palettes)
    uint32_t frames = U32(d, ft) / 4;                             // frame table runs up to the first frame
    std::vector<uint8_t> enc;

    // ---- Cut redrawn frames into 32x32 pieces (grid from the drawing's top-left; one piece per cell and
    // palette row, so each piece uses a single palette like the game's own).
    const uint8_t kHdr32[4] = {4, 4, 4, 4};
    PieceGeo g32;
    if (!Geo(kHdr32, &g32)) return false;
    std::vector<FrameRedraw> redraws;
    for (const FrameRedraw& r : redrawsIn)
        if (r.frame >= 0 && uint32_t(r.frame) < frames && r.w > 0 && r.h > 0 && r.px.size() == size_t(r.w) * r.h) redraws.push_back(r);
    std::vector<NewPiece> pieces;
    auto cut = [&](const FrameRedraw& r) {
        std::vector<NewPiece> out2;
        int minX = r.w, minY = r.h;
        for (int y = 0; y < r.h; y++) for (int x = 0; x < r.w; x++) if (r.px[size_t(y) * r.w + x]) { minX = (std::min)(minX, x); minY = (std::min)(minY, y); }
        if (minX == r.w) return out2;   // empty drawing
        int cellsX = (r.w - minX + 31) / 32, cellsY = (r.h - minY + 31) / 32;
        for (int ty = 0; ty < cellsY; ty++)
            for (int tx = 0; tx < cellsX; tx++) {
                uint64_t rows = 0;
                for (int y = 0; y < 32; y++) for (int x = 0; x < 32; x++) {
                    int X = minX + tx * 32 + x, Y = minY + ty * 32 + y;
                    if (X >= r.w || Y >= r.h) continue;
                    uint16_t v = r.px[size_t(Y) * r.w + X];
                    if (v & 15) rows |= 1ull << ((v >> 4) & 63);
                }
                for (int row = 0; row < 64; row++) {
                    if (!(rows >> row & 1)) continue;
                    NewPiece p;
                    p.frame = r.frame; p.row = row;
                    p.cx = r.x0 + minX + tx * 32;
                    p.cy = r.y0 + minY + ty * 32 - 1;   // piece row y lands at cy + y, y = 1..32
                    p.raw.assign(size_t(g32.bytes), 0);
                    for (int y = 0; y < 32; y++) for (int x = 0; x < 32; x++) {
                        int X = minX + tx * 32 + x, Y = minY + ty * 32 + y;
                        if (X >= r.w || Y >= r.h) continue;
                        uint16_t v = r.px[size_t(Y) * r.w + X];
                        if ((v & 15) && ((v >> 4) & 63) == row) PutPixel(p.raw, g32, x, y + 1, v & 15);
                    }
                    out2.push_back(std::move(p));
                }
            }
        return out2;
    };
    std::vector<std::vector<NewPiece>> perFrame;
    for (const FrameRedraw& r : redraws) perFrame.push_back(cut(r));

    // ---- Pre-cached frames (0..n-1) are built once at match load by FUN_140612180 into small fixed
    // buffers (<= 256 pieces), so their redraws must not replace them in place: each gets a new frame
    // number (appended to the frame table) and the animation steps showing it are moved there (below).
    int nPre = PrecachedFrames(ch);
    std::vector<int> frameId(redraws.size());
    uint32_t nextFrame = frames;
    for (size_t k = 0; k < redraws.size(); k++) {
        if (redraws[k].frame < nPre && nextFrame < 0x7FFF) {
            frameId[k] = int(nextFrame++);
            out->moved.push_back({redraws[k].frame, frameId[k]});
        } else {
            frameId[k] = redraws[k].frame;
        }
        for (auto& p : perFrame[k]) p.frame = frameId[k];
    }
    for (auto& v : perFrame) for (auto& p : v) pieces.push_back(std::move(p));
    perFrame.clear();

    // ---- Keep-direction boxes: the same frame cut again with each box mirrored in place, for a fighter facing left.
    // Pieces that come out the same are shared; the new ones carry frame -1 (not part of the normal frame).
    std::vector<std::vector<size_t>> left(redraws.size());
    bool anyLeft = false;
    for (size_t k = 0; k < redraws.size(); k++) {
        const FrameRedraw& r = redraws[k];
        if (r.keep.size() < 4) continue;
        FrameRedraw f = r;
        for (size_t b = 0; b + 3 < r.keep.size(); b += 4) {
            int x0 = (std::max)(0, r.keep[b]), y0 = (std::max)(0, r.keep[b + 1]);
            int x1 = (std::min)(r.w, r.keep[b] + r.keep[b + 2]), y1 = (std::min)(r.h, r.keep[b + 1] + r.keep[b + 3]);
            for (int y = y0; y < y1; y++)
                for (int a = x0, z = x1 - 1; a < z; a++, z--) std::swap(f.px[size_t(y) * r.w + a], f.px[size_t(y) * r.w + z]);
        }
        if (f.px == r.px) continue;
        const size_t normalEnd = pieces.size();
        for (NewPiece& p : cut(f)) {
            size_t at = SIZE_MAX;
            for (size_t j = 0; j < normalEnd && at == SIZE_MAX; j++)
                if (pieces[j].frame == frameId[k] && pieces[j].cx == p.cx && pieces[j].cy == p.cy && pieces[j].row == p.row && pieces[j].raw == p.raw) at = j;
            if (at == SIZE_MAX) { at = pieces.size(); p.frame = -1; pieces.push_back(std::move(p)); }
            left[k].push_back(at);
        }
        anyLeft |= !left[k].empty();
    }

    // ---- Graphics block: the file's [gfxTable, frameTable) with room for the new pieces' table entries.
    std::vector<uint8_t> src(ft - gt);
    if (!CopyBytes(d.p + gt, src.data(), src.size())) return false;
    uint32_t n0 = U32(File{src.data(), uint32_t(src.size())}, 0) / 4;   // table runs up to the first piece
    uint32_t m = uint32_t(pieces.size());
    std::vector<uint8_t>& gfx = out->gfx;
    gfx.assign(size_t(n0 + m) * 4, 0);
    for (uint32_t i = 0; i < n0; i++) { uint32_t o = U32(File{src.data(), uint32_t(src.size())}, i * 4) + m * 4; memcpy(&gfx[i * 4], &o, 4); }
    gfx.insert(gfx.end(), src.begin() + n0 * 4, src.end());
    src.clear();
    auto append = [&](const uint8_t hdr[4], const std::vector<uint8_t>& data) {
        uint32_t no = uint32_t(gfx.size());
        gfx.insert(gfx.end(), hdr, hdr + 4);
        gfx.insert(gfx.end(), data.begin(), data.end());
        while (gfx.size() & 3) gfx.push_back(0);
        return no;
    };

    // Piece edits: decompress, patch, re-encode, append, repoint.
    std::vector<uint8_t> raw;
    for (const PieceEdit& e : edits) {
        if (e.gi < 0 || uint32_t(e.gi) >= n0 || e.xyc.size() < 3) continue;
        File blk{gfx.data(), uint32_t(gfx.size())};
        uint32_t ro = U32(blk, uint32_t(e.gi) * 4);
        if (ro + 4 > blk.size) continue;
        PieceGeo g;
        if (!Geo(blk.p + ro, &g)) continue;
        raw.assign(size_t(g.bytes), 0);
        Lz(blk.p + ro + 4, blk.size - ro - 4, raw.data(), uint32_t(g.bytes));
        bool any = false;
        for (size_t k = 0; k + 2 < e.xyc.size(); k += 3) {
            int x = e.xyc[k], y = e.xyc[k + 1], c = e.xyc[k + 2] & 15;
            if (x < 0 || x >= g.uw || y < 1 || y > g.uh) continue;
            any |= PutPixel(raw, g, x, y, c);
        }
        if (!any || !Encode(raw, &enc)) continue;
        uint8_t hdr[4] = {blk.p[ro], blk.p[ro + 1], blk.p[ro + 2], blk.p[ro + 3]};
        uint32_t no = append(hdr, enc);
        memcpy(gfx.data() + size_t(e.gi) * 4, &no, 4);
        out->editedPieces++;
    }

    // New pieces from redraws: graphics indices n0, n0 + 1, ...
    std::vector<uint16_t> newGi(pieces.size(), 0);
    for (size_t k = 0; k < pieces.size(); k++) {
        if (!Encode(pieces[k].raw, &enc)) { Logf(log, "skin: encoding a redrawn piece failed"); return false; }
        uint32_t no = append(kHdr32, enc);
        memcpy(gfx.data() + (n0 + k) * 4, &no, 4);
        newGi[k] = uint16_t(n0 + k);
    }
    out->newPieces = int(pieces.size());

    // ---- Frame block (only when frames are redrawn): the file's [frameTable, palettes) plus a new record
    // per redrawn frame {u16 count, parts {s16 dx, s16 dy, u16 palette << 4, u16 graphics}}, positions
    // cumulative (pos -= d).
    if (!redraws.empty()) {
        // Copy with the table grown by one entry per moved frame (all offsets shift by that much).
        std::vector<uint8_t> fsrc(fend - ft);
        if (!CopyBytes(d.p + ft, fsrc.data(), fsrc.size())) return false;
        uint32_t extra = uint32_t(out->moved.size());
        std::vector<uint8_t>& frm = out->frm;
        frm.assign(size_t(frames + extra) * 4, 0);
        File fs{fsrc.data(), uint32_t(fsrc.size())};
        for (uint32_t i = 0; i < frames; i++) { uint32_t o = U32(fs, i * 4) + extra * 4; memcpy(&frm[i * 4], &o, 4); }
        frm.insert(frm.end(), fsrc.begin() + frames * 4, fsrc.end());
        for (size_t ri = 0; ri < redraws.size(); ri++) {
            const int fid = frameId[ri];
            while (frm.size() & 3) frm.push_back(0);
            uint32_t no = uint32_t(frm.size());
            std::vector<uint16_t> rec;
            int px = 0, py = 0;
            for (size_t k = 0; k < pieces.size(); k++) {
                if (pieces[k].frame != fid) continue;
                rec.push_back(uint16_t(int16_t(px - pieces[k].cx)));
                rec.push_back(uint16_t(int16_t(py - pieces[k].cy)));
                rec.push_back(uint16_t((pieces[k].row & 63) << 4));
                rec.push_back(newGi[k]);
                px = pieces[k].cx; py = pieces[k].cy;
            }
            uint16_t count = uint16_t(rec.size() / 4);
            frm.insert(frm.end(), reinterpret_cast<uint8_t*>(&count), reinterpret_cast<uint8_t*>(&count) + 2);
            frm.insert(frm.end(), reinterpret_cast<uint8_t*>(rec.data()), reinterpret_cast<uint8_t*>(rec.data() + rec.size()));
            memcpy(frm.data() + size_t(fid) * 4, &no, 4);
            out->redrawnFrames++;
        }
        if (anyLeft) {   // facing left: the same block, the frames with keep-direction boxes re-pointed
            std::vector<uint8_t>& fr = out->frmLeft;
            fr = frm;
            for (size_t ri = 0; ri < redraws.size(); ri++) {
                if (left[ri].empty()) continue;
                while (fr.size() & 3) fr.push_back(0);
                uint32_t no = uint32_t(fr.size());
                std::vector<uint16_t> rec{uint16_t(left[ri].size())};
                int px = 0, py = 0;
                for (size_t k : left[ri]) {
                    rec.push_back(uint16_t(int16_t(px - pieces[k].cx)));
                    rec.push_back(uint16_t(int16_t(py - pieces[k].cy)));
                    rec.push_back(uint16_t((pieces[k].row & 63) << 4));
                    rec.push_back(newGi[k]);
                    px = pieces[k].cx; py = pieces[k].cy;
                }
                fr.insert(fr.end(), reinterpret_cast<uint8_t*>(rec.data()), reinterpret_cast<uint8_t*>(rec.data() + rec.size()));
                memcpy(fr.data() + size_t(frameId[ri]) * 4, &no, 4);
            }
        }
    }

    // ---- Animation block (only when pre-cached frames moved): the whole animation file, with every
    // script step that shows a moved frame pointed at its new number and the pre-cache flag cleared.
    if (!out->moved.empty()) {
        File a = GetFile(0x10C + ch);
        if (!a.p || a.size < 0x400) { out->moved.clear(); return true; }
        std::vector<uint8_t>& anm = out->anm;
        anm.resize(a.size);
        if (!CopyBytes(a.p, anm.data(), a.size)) { anm.clear(); out->moved.clear(); return true; }
        File ab{anm.data(), uint32_t(anm.size())};
        std::vector<int> to(0x8000, -1);
        for (auto& mv : out->moved) to[size_t(mv.first)] = mv.second;
        uint32_t setOfs = ch == 0x34 ? 0x200 : 0x100;
        // Groups: offsets at setOfs until the table runs into the first group's list.
        uint32_t minG = UINT32_MAX;
        std::vector<uint32_t> groups;
        for (uint32_t g = 0; g < 256; g++) {
            uint32_t o = setOfs + g * 4;
            if (o >= minG || o + 4 > ab.size) break;
            uint32_t v = U32(ab, o);
            if (!v || v >= ab.size || v < setOfs) break;
            groups.push_back(v);
            minG = (std::min)(minG, v);
        }
        std::vector<uint8_t> done(ab.size / 4 + 1, 0);   // steps already patched (by offset / 4)
        for (size_t gi = 0; gi < groups.size(); gi++) {
            uint32_t start = groups[gi], end = UINT32_MAX, minScript = UINT32_MAX;
            for (uint32_t v : groups) if (v > start && v < end) end = v;
            for (uint32_t an = 0; an < 512; an++) {
                uint32_t o = start + an * 4;
                if (o >= end || o + 4 > ab.size) break;
                uint32_t so = U32(ab, o);
                if (!so || so >= ab.size) break;
                minScript = (std::min)(minScript, so);
                if (o >= minScript) break;
                uint32_t p = so;
                for (int s = 0; s < 400; s++) {
                    if (p + 20 > ab.size || done[p / 4]) break;
                    done[p / 4] = 1;
                    uint8_t dur = anm[p + 2], fl = anm[p + 3];
                    uint32_t fv = U32(ab, p + 4);
                    if (dur && fv != 0xFFFFFFFF) {
                        int f = int(fv & 0x7FFF);
                        if (to[size_t(f)] >= 0) {
                            uint32_t nv = (fv & 0xFFFF0000u) | uint32_t(to[size_t(f)]);   // new frame, flag cleared
                            memcpy(&anm[p + 4], &nv, 4);
                            out->movedSteps++;
                        }
                    }
                    p += 20;
                    if (fl & 0x80) {
                        uint32_t j = U32(ab, p);
                        if (!j || j >= ab.size) break;
                        p = j;
                    }
                }
            }
        }
    }
    return true;
}

namespace {
bool Render(int ch, int frame, int set, const uint16_t (*pals)[16], const SkinData* skin, gfx::Image* img,
            int w, int h, int ox, int oy) {
    img->width = w; img->height = h;
    img->px.assign(size_t(w) * h, 0);
    if (ch < 0 || ch > 0x3A || frame < 0) return false;
    File d = GetFile(0xD1 + ch);
    if (!d.p || d.size < 0x40) return false;
    __try {
        uint32_t gfxTbl = U32(d, 0), frmTbl = U32(d, 4), palTbl = U32(d, 8);
        // Graphics come from the file, or from the skin's copy of its graphics block (table at offset 0).
        File gf = d;
        if (skin && !skin->gfx.empty()) { gf = File{skin->gfx.data(), uint32_t(skin->gfx.size())}; gfxTbl = 0; }
        // Frames come from the file, or from the skin's frame block (frame table at offset 0); a redrawn
        // pre-cached frame lives under its new number there.
        File ff = d;
        if (skin && !skin->frm.empty()) {
            ff = File{skin->frm.data(), uint32_t(skin->frm.size())}; frmTbl = 0;
            for (const auto& mv : skin->moved) if (mv.first == frame) { frame = mv.second; break; }
        }
        uint32_t fr = frmTbl + U32(ff, frmTbl + frame * 4);
        if (fr + 2 > ff.size) return false;
        int count = U16(ff, fr);
        if (count > 400) return false;
        int cx = 0, cy = 0;
        for (int k = 0; k < count; k++) {
            uint32_t pp = fr + 2 + k * 8;
            if (pp + 8 > ff.size) return false;
            int16_t qx = int16_t(U16(ff, pp)), qy = int16_t(U16(ff, pp + 2));
            uint16_t fl = U16(ff, pp + 4), gi = U16(ff, pp + 6);
            cx -= qx; cy -= qy;
            uint32_t rec = gfxTbl + U32(gf, gfxTbl + gi * 4);
            if (rec + 4 > gf.size) continue;
            int uw = gf.p[rec] * 8, uh = gf.p[rec + 1] * 8, pw = gf.p[rec + 2] * 8, ph = gf.p[rec + 3] * 8;
            int bytes = pw * ph / 2;
            if (bytes <= 0 || bytes > 0x40000) continue;
            if (g_buf.size() < size_t(bytes)) g_buf.resize(bytes);
            Lz(gf.p + rec + 4, gf.size - rec - 4, g_buf.data(), bytes);
            int T, rows; const uint8_t* order;
            if (ph < pw) { T = ph >= 32 ? 32 : ph; rows = ph / T; order = TileOrder(true, ph >= 32 ? rows : 1); }
            else { T = pw >= 32 ? 32 : pw; rows = ph / T; order = TileOrder(false, pw >= 32 ? pw / T : 1); }
            if (!order || T <= 0) continue;
            int tileBytes = T * T / 2, nt = bytes / tileBytes;
            uint32_t po = palTbl + (set * 8 + ((fl >> 4) & 7)) * 32;
            if (po + 32 > d.size) po = palTbl;
            const uint16_t* over = pals ? pals[(fl >> 4) & 7] : nullptr;
            bool mx = (fl & 0x8000) != 0, my = (fl & 0x4000) != 0;
            (void)uh;
            for (int t = 0; t < nt && t < 256; t++) {
                int tx = order[t * 2], ty = order[t * 2 + 1];
                for (int y = 0; y < T; y++)
                    for (int x = 0; x < T; x++) {
                        int i = Twiddle(x, y, T);
                        uint8_t b = g_buf[t * tileBytes + (i >> 1)];
                        int c = (i & 1) ? b >> 4 : b & 0xF;
                        if (!c) continue;
                        uint16_t argb = over ? over[c] : U16(d, po + c * 2);
                        int sx = tx * T + x, syUp = (rows - ty) * T - y;
                        if (mx) sx = uw - 1 - sx;
                        if (my) syUp = ph - syUp + 1;
                        int dx = ox + cx + sx, dy = oy + cy + syUp;
                        if (dx < 0 || dy < 0 || dx >= w || dy >= h) continue;
                        // the FIRST part is on top, as in the game (TheSplitScreenGuy 2026-12-06: Tron's select preview had
                        // Gustaff drawn over her - her parts come first in the frame, the mech's after): never
                        // paint over a pixel an earlier part already set
                        if (img->px[size_t(dy) * w + dx]) continue;
                        uint32_t r = ((argb >> 8) & 0xF) * 17, g = ((argb >> 4) & 0xF) * 17, bl = (argb & 0xF) * 17;
                        img->px[size_t(dy) * w + dx] = 0xFF000000u | (bl << 16) | (g << 8) | r;   // R,G,B,A bytes
                    }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}
}  // namespace

}  // namespace sprdata
