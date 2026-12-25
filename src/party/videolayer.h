// Video layers for custom stages (2026-12-24; plan and numbers in docs\video-layers-plan.md).
//
// A layer with "video": "file.avi" shows a film instead of its picture. The file is a plain Motion-JPEG AVI: every
// frame a JPEG of its own, so any frame can be shown at any time (loops and jumps cost nothing) and the decoder is the
// Windows picture decoder the stage pictures use already - no video codec on the machine, no library to ship.
//
// Threads: Open on the stage's loading thread; SetActive / Tick on the game thread; Now on the draw thread; each playing
// clip has a worker that reads and decodes ahead into a small ring. The game thread never waits for it: a late
// frame leaves the last picture up. The clock moves in Tick, once a game step, so a pause freezes the film.
// Sound in the file is ignored.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "gfx.h"

namespace videolayer {

struct Options {
    bool loop = true;              // false: plays once and holds its last frame
    float speed = 1.f;             // 0.05 .. 4
    float start = 0.f;             // seconds into the film
    float loopFrom = 0.f;          // the part that repeats, seconds (loopTo 0 = the film's end): an intro, then a loop
    float loopTo = 0.f;
};

constexpr uint32_t kMaxW = 1920, kMaxH = 1088;
constexpr int kMaxClips = 3;                       // playing at once on one stage
constexpr double kMaxPixelRate = 1920.0 * 1088 * 60;   // of all of them together, pixels a second

struct Clip;
using ClipPtr = std::shared_ptr<Clip>;

void SetLog(void (*log)(const char*));
bool ValidFile(const std::string& name);           // a plain <name>.avi, no path
// Reads the file's index and its first shown frame (*first: exact size, RGBA). Null when the file is missing, damaged, too big or
// not Motion-JPEG: the layer then keeps its still picture.
ClipPtr Open(const std::wstring& path, const Options& opt, gfx::Image* first);

// The clips of the stage now on (empty: none). Clips no longer listed stop: their worker ends by itself, their textures are let
// go a few frames later. reserve(n) gives n texture ids in a row, scratch as gfx::CreateLoose.
void SetActive(const std::vector<ClipPtr>& clips, uint32_t (*reserve)(size_t n), uint32_t scratch);
void Tick();                                       // once a game step
// The texture that holds the clip's picture now; false = not ready (or failed): draw the still picture.
bool Now(const Clip& c, uint32_t* tex, uint32_t* w, uint32_t* h);

}  // namespace videolayer
