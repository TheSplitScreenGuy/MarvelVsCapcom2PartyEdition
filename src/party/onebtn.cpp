// One-button Special / Hyper (onebtn.h). Works like the collection's own playback (FUN_14003AD50), which only knows its two
// players: the moves come from the game's tables in memory, nothing is copied into the mod.
//   Move table of MvC2: 0x140A35020 + index * 0x2C2C + 0x42C, 20-byte entries {hero id, name, motion id, ?, flags}, end = id < 0;
//     flags: 0x10 special / 0x20 hyper, low 4 bits = direction code (0 = none held), bits 8+ = the forms of the hero
//     (Zangief / Mecha-Zangief, Sakura / Dark Sakura) that have it. index = byte 0x140A4E06B + 5 * 80.
//   Motions: pointers at 0x140A33FA0 + (motion id - 0x14) * 8 to pairs {frames | kind << 16, word facing right}, end -1
//     (once) or -2 (the last two steps again while the button is held = mashing).
#include "onebtn.h"
#include "game.h"
#include "input.h"
#include <cstdio>
#include <cstdlib>

namespace onebtn {
namespace {

constexpr uintptr_t kIndexByte = 0x140A4E06B + 5 * 80;
constexpr uintptr_t kMoveTables = 0x140A35020;
constexpr size_t    kMoveStride = 0x2C2C, kMoveFirst = 0x42C;
constexpr int       kMoveMax = 0x200;
constexpr uintptr_t kMotions = 0x140A33FA0;
constexpr uintptr_t kMashButtons = 0x140A33F74;   // 3 words
constexpr uintptr_t kImage = 0x140000000, kImageEnd = 0x1440E8000;
constexpr uint32_t  kSides = game::kLeft | game::kRight, kDirs = kSides | game::kUp | game::kDown;
constexpr size_t    kFacingRight = 0x282;

struct Move { int32_t ch, name, motion, x, flags; };
struct Step { int32_t t; uint32_t w; };

struct State {
    const Step* step = nullptr;   // the next step; nullptr = nothing plays
    uint32_t word = 0;            // the step's word, facing right
    int left = 0, kind = 0, loops = 0;
    uint32_t button = 0, prevOne = 0, out = 0;
    uintptr_t rec = 0;
    uint8_t ch = 0;
    uint64_t frame = 0;
};
State g_s[input::kMaxPlayers];
void (*g_log)(const char*) = nullptr;

// The form of a hero with two (0 = normal, 1 = Mecha-Zangief / Dark Sakura).
int Form(uintptr_t, uint8_t) { return 0; }

int FindMotion(uint8_t ch, int form, int kind, int dir) {
    const auto* m = reinterpret_cast<const Move*>(kMoveTables + *reinterpret_cast<const uint8_t*>(kIndexByte) * kMoveStride + kMoveFirst);
    int hit[8], n = 0;
    for (int k = 0; k < kMoveMax && m[k].ch >= 0; k++) {
        if (m[k].ch != ch && m[k].ch != 0xFF) continue;
        if ((m[k].flags & 0xF0) != kind || (m[k].flags & 0xF) != dir) continue;
        if ((ch == 0x01 || ch == 0x22) && !((m[k].flags >> 8) & (1 << form))) continue;
        if (n < 8) hit[n++] = m[k].motion & 0xFFFF;
    }
    if (!n) return 0;
    int id = hit[n > 1 ? rand() % n : 0];
    // Four numbers stand for two motions, one per form.
    static const int kPair[4][2] = {{0x4F, 0x34}, {0x34, 0x47}, {0x59, 0x41}, {0x41, 0x43}};
    if (id >= 0x17 && id <= 0x1A) id = kPair[id - 0x17][form ? 1 : 0];
    return id;
}

const Step* Pick(uint8_t ch, int form, int kind, uint32_t held, bool right, int* id) {
    // The collection's order: up, down + forward, down + back, forward, down, back, then no direction.
    const uint32_t fwd = right ? game::kRight : game::kLeft, back = kSides ^ fwd;
    const struct { uint32_t mask; int code; } kTry[7] = {
        {game::kUp, 8}, {game::kDown | fwd, 6}, {game::kDown | back, 5}, {fwd, 2}, {game::kDown, 4}, {back, 1}, {0, 0}};
    for (const auto& t : kTry) {
        if ((held & t.mask) != t.mask) continue;
        if (int m = FindMotion(ch, form, kind, t.code)) {
            *id = m;
            if (m < 0x14 || m > 0x200) return nullptr;
            const uintptr_t p = *reinterpret_cast<const uintptr_t*>(kMotions + (m - 0x14) * 8);
            return p > kImage && p < kImageEnd ? reinterpret_cast<const Step*>(p) : nullptr;
        }
    }
    return nullptr;
}

// One frame of the motion. false = over (the button was let go).
bool Advance(State& s, uint32_t one) {
    if (--s.left > 0) return true;
    for (;;) {
        const int32_t t = s.step->t;
        if (t >= 0) {
            s.kind = t >> 16;
            s.left = (t & 0xFFFF) < 2 ? 2 : (t & 0xFFFF);
            if (s.kind == 2) s.left = 1 + (rand() & 1);
            s.word = s.step->w;
            if (s.kind == 3) { s.left = 1; s.word |= reinterpret_cast<const uint32_t*>(kMashButtons)[rand() % 3]; }
            s.step++;
            return true;
        }
        if (!(one & s.button)) return false;
        if (t == -2 && ++s.loops <= 40) { s.step -= 2; continue; }
        s.word &= 0xFA08;   // the attack button stays held as long as the player holds theirs, the directions are free again
        s.kind = 1; s.left = 1;
        return true;
    }
}

uint32_t Run(State& s, int player, uint32_t word, uint32_t one, bool gap) {
    const uint32_t press = gap ? 0 : one & ~s.prevOne;
    s.prevOne = one;
    if (gap) s.step = nullptr;   // (another hero, or the match was left: a held button counts from its next press)
    const bool right = *reinterpret_cast<const uint8_t*>(s.rec + kFacingRight) != 0;
    if (press && !s.step) {
        const bool isHyper = (press & input::kOneHyper) != 0;
        int id = 0;
        s.step = Pick(s.ch, Form(s.rec, s.ch), isHyper ? 0x20 : 0x10, word & kDirs, right, &id);
        s.button = isHyper ? input::kOneHyper : input::kOneSpecial;
        s.left = s.loops = 0;
        static int logs = 0;
        if (g_log && logs < 400) {
            logs++;
            char b[128];
            sprintf_s(b, "one-button: player %d hero %02X %s, held %02X facing %s: motion %02X%s", player + 1, s.ch, isHyper ? "hyper" : "special",
                      word & kDirs, right ? "right" : "left", id, s.step ? "" : " (none)");
            g_log(b);
        }
    }
    if (!s.step) return word;
    if (!Advance(s, one)) { s.step = nullptr; return word; }
    uint32_t w = s.word;
    if (!right && (w & kSides)) w ^= kSides;
    if (s.kind) {   // the player's own directions too, unless the motion holds the opposite one
        if ((word & game::kRight) && !(w & game::kLeft)) w |= game::kRight;
        if ((word & game::kLeft) && !(w & game::kRight)) w |= game::kLeft;
        if ((word & game::kDown) && !(w & game::kUp)) w |= game::kDown;
        if ((word & game::kUp) && !(w & game::kDown)) w |= game::kUp;
    }
    return w;
}

}  // namespace

uint32_t Filter(int player, uintptr_t rec, uint32_t word, uint32_t one, uint64_t frame) {
    if (player < 0 || player >= input::kMaxPlayers || !rec) return word;
    State& s = g_s[player];
    __try {
        if (frame == s.frame && rec == s.rec) return s.out;
        const uint8_t ch = *reinterpret_cast<const uint8_t*>(rec + game::kCharId);
        const bool gap = frame != s.frame + 1 || rec != s.rec || ch != s.ch;
        s.frame = frame; s.rec = rec; s.ch = ch;
        s.out = Run(s, player, word, one, gap);
        return s.out;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        s.step = nullptr;
        return word;
    }
}

bool Playing(int player, uint64_t frame) {
    if (player < 0 || player >= input::kMaxPlayers) return false;
    const State& s = g_s[player];
    return s.step && frame - s.frame <= 1;
}

void SetLog(void (*log)(const char*)) { g_log = log; }

}  // namespace onebtn
