#include "animedit.h"
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>
#include "sprdata.h"

namespace animedit {
namespace {

// Script step, 20 bytes: +1 event, +2 ticks, +3 0x80 = last step (a u32 jump offset from the block's start follows),
// +4 u32 frame, +0xB shake, +0xC sound, +0x12 box record.
constexpr size_t kStep = 20;
constexpr size_t kGroups = 0x100;   // u32 offset per group -> u32 script offset per anim

struct Step { uint8_t frame, move, stop; };   // the drawing, ticks he moves on it, then ticks he stands on it (stomp)
// Abyss 1 walk back: his walk forward in reverse. He moves back 5.0 units (3 drawn pixels) a tick, so each drawing
// lasts as long as that takes to cover its planted foot's travel (measured: dumps\abyss-walkback\feet.py), and the
// foot stays put on the floor. The two stomps keep the forward walk's 10 ticks of standing still.
const Step kAbyssBack[] = {
    {99, 3, 0}, {98, 3, 0}, {97, 3, 10}, {96, 3, 0}, {95, 2, 0}, {94, 2, 0}, {93, 2, 0}, {92, 3, 0}, {91, 5, 0}, {90, 4, 0},
    {89, 3, 0}, {88, 3, 0}, {87, 2, 10}, {86, 2, 0}, {85, 3, 0}, {84, 2, 0}, {83, 3, 0}, {82, 3, 0}, {101, 5, 0}, {100, 3, 0},
};
struct Change { int ch, group, anim, from; const Step* steps; size_t count; };   // anim = `steps`, copied from the steps of `from`
const Change kChanges[] = {
    {0x18, 0, 3, 2, kAbyssBack, sizeof(kAbyssBack) / sizeof(kAbyssBack[0])},
};

struct Block { std::vector<uint8_t> d; size_t orig = 0; };
std::mutex g_mx;
std::map<std::pair<int, const uint8_t*>, Block*> g_bySrc;
std::map<uintptr_t, Block*> g_ours;
std::vector<std::unique_ptr<Block>> g_keep;   // never freed: a fighter may still point at one

bool Get32(const std::vector<uint8_t>& b, size_t at, uint32_t* v) {
    if (at > b.size() || b.size() - at < 4) return false;
    memcpy(v, b.data() + at, 4);
    return true;
}

bool Retime(std::vector<uint8_t>& b, const Change& c) {
    uint32_t list = 0, p = 0, jump = 0;
    if (!Get32(b, kGroups + size_t(c.group) * 4, &list) || !Get32(b, size_t(list) + size_t(c.from) * 4, &p)) return false;
    const size_t entry = size_t(list) + size_t(c.anim) * 4;
    if (entry > b.size() || b.size() - entry < 4) return false;
    std::vector<std::vector<uint8_t>> steps;
    const uint32_t first = p;
    for (;;) {
        if (p > b.size() || b.size() - p < kStep || steps.size() >= 256) return false;
        steps.emplace_back(b.begin() + p, b.begin() + p + kStep);
        p += kStep;
        if (steps.back()[3] & 0x80) break;
    }
    if (!Get32(b, p, &jump)) return false;
    // Abyss's walk runs an intro part first and then jumps on to the loop: follow the jump to a new part.
    if (jump != first && (jump < first || jump >= p)) {
        p = jump;
        for (;;) {
            if (p > b.size() || b.size() - p < kStep || steps.size() >= 256) return false;
            steps.emplace_back(b.begin() + p, b.begin() + p + kStep);
            p += kStep;
            if (steps.back()[3] & 0x80) break;
        }
    }
    std::vector<std::vector<uint8_t>> out;
    for (size_t i = 0; i < c.count; i++) {
        const Step& w = c.steps[i];
        const std::vector<uint8_t>* src = nullptr;
        for (const auto& s : steps) {
            uint32_t f = 0;
            if (Get32(s, 4, &f) && f == w.frame) { src = &s; break; }
        }
        if (!src) return false;   // not the script we know
        std::vector<uint8_t> s = *src;
        s[3] &= 0x7F;
        if (w.move) {   // event 0 = he moves; shake and sound belong to the stomp
            std::vector<uint8_t> m = s;
            m[1] = 0;
            m[2] = w.move;
            if (w.stop) m[0xB] = m[0xC] = 0;
            out.push_back(m);
        }
        if (w.stop) { s[1] = 1; s[2] = w.stop; out.push_back(s); }
    }
    if (out.empty()) return false;
    out.back()[3] |= 0x80;
    while (b.size() & 3) b.push_back(0);
    const uint32_t at = uint32_t(b.size());
    for (const auto& s : out) b.insert(b.end(), s.begin(), s.end());
    uint8_t j[4];
    memcpy(j, &at, 4);
    b.insert(b.end(), j, j + 4);
    memcpy(b.data() + entry, &at, 4);
    return true;
}

}  // namespace

bool Has(int ch) {
    for (const Change& c : kChanges) if (c.ch == ch) return true;
    return false;
}

const uint8_t* Anim(int ch, const uint8_t* src, size_t srcSize) {
    std::lock_guard<std::mutex> lk(g_mx);
    auto key = std::make_pair(ch, src);
    auto it = g_bySrc.find(key);
    if (it != g_bySrc.end()) return it->second ? it->second->d.data() : nullptr;
    auto b = std::make_unique<Block>();
    if (!src || !srcSize) {
        if (!sprdata::FileBytes(0x10C + ch, &b->d)) return nullptr;   // not loaded yet: try again later
        if (src) memcpy(b->d.data(), src, b->d.size());
    } else {
        b->d.assign(src, src + srcSize);
    }
    b->orig = b->d.size();
    bool ok = false;
    for (const Change& c : kChanges) if (c.ch == ch) ok |= Retime(b->d, c);
    if (!ok) { g_bySrc[key] = nullptr; return nullptr; }
    const uint8_t* p = b->d.data();
    g_ours[reinterpret_cast<uintptr_t>(p)] = b.get();
    g_bySrc[key] = b.get();
    g_keep.push_back(std::move(b));
    return p;
}

bool IsOurs(uintptr_t p) {
    std::lock_guard<std::mutex> lk(g_mx);
    return g_ours.count(p) != 0;
}

bool InTail(uintptr_t block, uintptr_t script) {
    std::lock_guard<std::mutex> lk(g_mx);
    auto it = g_ours.find(block);
    return it != g_ours.end() && script >= block + it->second->orig && script <= block + it->second->d.size();
}

}  // namespace animedit
