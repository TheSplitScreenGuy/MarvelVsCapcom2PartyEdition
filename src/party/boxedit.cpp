#include "boxedit.h"
#include "sprdata.h"
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <set>

namespace boxedit {
namespace {

struct Edits {
    std::vector<uint8_t> rec, geo;
    std::vector<std::pair<uint32_t, uint16_t>> steps;
    std::map<const uint8_t*, std::vector<uint8_t>*> anims;   // source block (null = the game's) -> our copy
};
std::mutex g_mx;
std::wstring g_dir;
Edits* g_cur[0x3B] = {};
// Every block ever handed out stays alive (fighters / effects may still point at an old one after a save).
std::vector<std::unique_ptr<Edits>> g_keep;
std::vector<std::unique_ptr<std::vector<uint8_t>>> g_keepAnim;
std::set<uintptr_t> g_ours;

bool ReadAll(const std::wstring& p, std::string* out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"rb") || !f) return false;
    char buf[65536];
    size_t n;
    out->clear();
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out->append(buf, n);
    fclose(f);
    return true;
}
int Hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
bool HexField(const std::string& j, const char* key, std::vector<uint8_t>* out) {
    size_t k = j.find(std::string("\"") + key + "\"");
    if (k == std::string::npos) return false;
    size_t q = j.find('"', j.find(':', k) + 1);
    if (q == std::string::npos) return false;
    out->clear();
    for (size_t i = q + 1; i + 1 < j.size() && j[i] != '"'; i += 2) {
        int a = Hex(j[i]), b = Hex(j[i + 1]);
        if (a < 0 || b < 0) return false;
        out->push_back(uint8_t(a * 16 + b));
    }
    return true;
}
void StepsField(const std::string& j, std::vector<std::pair<uint32_t, uint16_t>>* out) {
    out->clear();
    size_t k = j.find("\"steps\"");
    if (k == std::string::npos) return;
    size_t i = j.find('[', k);
    if (i == std::string::npos) return;
    i++;
    while (i < j.size()) {
        size_t a = j.find('[', i), e = j.find(']', i);
        if (a == std::string::npos || e < a) break;   // the outer list's end
        unsigned long off = 0, rec = 0;
        if (sscanf_s(j.c_str() + a, "[%lu,%lu]", &off, &rec) == 2 || sscanf_s(j.c_str() + a, "[ %lu , %lu ]", &off, &rec) == 2)
            out->push_back({uint32_t(off), uint16_t(rec)});
        i = j.find(']', a) + 1;
    }
}

void LoadLocked(int ch) {
    g_cur[ch] = nullptr;
    if (g_dir.empty()) return;
    wchar_t sub[48];   // (was 16: too short for this path -> swprintf_s aborted the game at start-up, 2026-12-09)
    swprintf_s(sub, L"\\%02X\\boxes\\edits.json", ch);   // (a sub-folder: <CH>\*.json are palettes)
    std::string j;
    if (!ReadAll(g_dir + sub, &j)) return;
    auto e = std::make_unique<Edits>();
    if (!HexField(j, "rec", &e->rec) || !HexField(j, "geo", &e->geo)) return;
    // Sanity: whole tables, at least the game's sizes (record numbers are u16, shape numbers 13 bits).
    if (e->rec.size() % 16 || e->geo.size() % 8 || e->rec.size() < sprdata::FileSize(0x147 + ch) || e->geo.size() < sprdata::FileSize(0x182 + ch) ||
        e->rec.size() > 65536 * 16 || e->geo.size() > 8192 * 8)
        return;
    StepsField(j, &e->steps);
    g_ours.insert(reinterpret_cast<uintptr_t>(e->rec.data()));
    g_ours.insert(reinterpret_cast<uintptr_t>(e->geo.data()));
    g_cur[ch] = e.get();
    g_keep.push_back(std::move(e));
}

}  // namespace

void SetDir(const std::wstring& paletteDir) {
    std::lock_guard<std::mutex> lk(g_mx);
    g_dir = paletteDir;
    // (The game's file sizes are checked in LoadLocked: before MvC2 runs FileSize is 0, so loading works then too.)
    for (int ch = 0; ch < 0x3B; ch++) LoadLocked(ch);
}

void Reload(int ch) {
    if (ch < 0 || ch >= 0x3B) return;
    std::lock_guard<std::mutex> lk(g_mx);
    LoadLocked(ch);
}

bool Has(int ch) {
    std::lock_guard<std::mutex> lk(g_mx);
    return ch >= 0 && ch < 0x3B && g_cur[ch];
}
bool Any() {
    std::lock_guard<std::mutex> lk(g_mx);
    for (Edits* e : g_cur) if (e) return true;
    return false;
}
const uint8_t* Records(int ch) {
    std::lock_guard<std::mutex> lk(g_mx);
    return ch >= 0 && ch < 0x3B && g_cur[ch] ? g_cur[ch]->rec.data() : nullptr;
}
const uint8_t* Shapes(int ch) {
    std::lock_guard<std::mutex> lk(g_mx);
    return ch >= 0 && ch < 0x3B && g_cur[ch] ? g_cur[ch]->geo.data() : nullptr;
}
const uint8_t* Anim(int ch, const uint8_t* src, size_t srcSize) {
    std::lock_guard<std::mutex> lk(g_mx);
    if (ch < 0 || ch >= 0x3B || !g_cur[ch]) return nullptr;
    Edits& e = *g_cur[ch];
    if (e.steps.empty()) return nullptr;   // (record / shape edits only: the fighter's own block is fine)
    auto it = e.anims.find(src);
    if (it != e.anims.end()) return it->second->data();
    auto blk = std::make_unique<std::vector<uint8_t>>();
    if (src) blk->assign(src, src + srcSize);
    else if (!sprdata::FileBytes(0x10C + ch, blk.get())) return nullptr;
    for (const auto& s : e.steps)
        if (s.first + 0x14 <= blk->size()) memcpy(blk->data() + s.first + 0x12, &s.second, 2);
    const uint8_t* p = blk->data();
    g_ours.insert(reinterpret_cast<uintptr_t>(p));
    e.anims[src] = blk.get();
    g_keepAnim.push_back(std::move(blk));
    return p;
}
bool IsOurs(uintptr_t p) {
    std::lock_guard<std::mutex> lk(g_mx);
    return g_ours.count(p) != 0;
}

}  // namespace boxedit
