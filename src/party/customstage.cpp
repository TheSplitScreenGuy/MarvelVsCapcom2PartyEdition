#include "hyperbg.h"
#include "gpuab.h"
#include "customstage.h"
#define NOMINMAX
#include <windows.h>
#include "platdefaults.h"
#include <wincodec.h>
#include <psapi.h>
#include <algorithm>
#include <random>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include "game.h"
#include "gfx.h"
#include "stagecfg.h"
#include "stagelight.h"
#include "atmos.h"
#include "input.h"
#include "shaderfx.h"
#include "stagesnd.h"
#include "drshared.h"
#include "menuovl.h"
#include "simul.h"
#include "selgame.h"
#include "music.h"
#include "shadow.h"
#include "videolayer.h"

float PartyStageCamX();   // party.cpp: the Hero Clash camera's x ("camera" triggers)
bool PartyFloorLift(float lift);   // party.cpp: every hero up by lift (Hero Clash camera only; false = not now)
void PartySetFallCam(float c);     // party.cpp: the Hero Clash camera this far above its height (a breaking floor's fall)
void PartyFallDeck(float y); float PartyFallGround(float x, float y);   // party.cpp: a fall onto a floor without ground ("noFloorFrom")
void PartyStageGravity(float k);   // party.cpp: every frame: a trigger's "gravity" on the heroes in the air (1 = as usual)
void PartyFallGravity(float k);    // party.cpp: every frame of a fall: heroes in the air fall with gravity x k (k <= 0: restore)
void PartyFallDrive(int phase, float k);   // party.cpp: the smooth fall (1 the break, 2 every frame, 0 over)
void PartyRegularWalls(float mw, float sw, float sc);  // party.cpp: a regular match's camera / walls held inside the stage's ends (all 0 = the game's own)
constexpr int kMaxPlatforms = 16, kMaxSolids = 64;
void PartySetLeaving(const uint8_t* go, int n);   // party.cpp: after PartySetSolids, one flag for each floor (platforms, then solid boxes): it switches off within the next seconds
void PartySetSolids(const float* b, int n);   // party.cpp: n solid boxes ("colliders") as (x0, x1, bottom y, top y - both at the box's middle -, slope: height gained per unit to the right) - floor, walls and ceiling for the fighters
void PartySetSticky(const uint8_t* plat, int np, const uint8_t* box, int nb, const uint8_t* kill, int nk);   // party.cpp: after the other three, 1 = nobody walks off its edges ("stickyEdges")
void PartyHoloApply(bool switched, bool stage);   // party.cpp: after all of these: the Danger Room's hologram floor over a new stage's gaps
void PartyMoveFloors(const float* od, int nOld, const float* nd, int nNew);   // party.cpp: before PartySetPlatforms / Solids: how far each floor (platforms, then solid boxes; dx, dy) went since the last frame, by its old and by its new number ("boxesMove")
void PartySetHurts(const float* h, int n);   // party.cpp: n hurt boxes, 8 values each: as PartySetSolids, then damage (% of full health), knockback 1..4 and launch height (0 = the hit's own)
void PartySetKills(const float* k, int n, bool noFloor);   // party.cpp: n kill boxes (as PartySetSolids); one reaching under the floor is a hole in it; noFloor: no floor at all
void PartySetPlatforms(const float* p, int n);   // party.cpp: n platforms as (x0, x1, surface y) - the fighters' floors

namespace customstage {
namespace {

void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[300];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}
// Hero Clash "Platforms" setting (customstage.h PlatformsOn): -1 = not read from party.ini yet
volatile LONG g_platOn = -1;
// Danger Room PLATFORMS row (TheSplitScreenGuy 2026-12-19): -1 = the stage selector's setting, 0 on, 1 off, 2 random per stage.
// g_drPlatLive: a Danger Room with its own setting is the match now; g_drPlatNow: platforms on for the stage it shows.
volatile LONG g_drPlatMode = -1, g_drPlatLive = 0, g_drPlatNow = 1;
// always: the stage says "platformsAlways" (TheSplitScreenGuy 2026-12-27, the museum map: its upper floors need them), so neither the
// selector's PLATFORMS nor the Danger Room's row turns them off. Arcade and regular matches still have none.
bool PlatformsHidden(bool always = false) {
    // Party Edition Arcade (TheSplitScreenGuy 2026-12-19, Tag Team and Team Brawl): no platforms at all - not drawn, nobody stands on
    // them - whatever the stage or the selector's PLATFORMS setting says. Versus / Hero Clash keep them.
    if (selgame::ArcadeLaunch()) return true;
    // Regular matches (Versus / Training, not Hero Clash) have no platforms either (TheSplitScreenGuy 2026-12-21: "platforms off
    // there"): nobody could stand on them (clash::PlatformFloor is Hero Clash only), so they aren't drawn; the selector shows
    // thumb_noplat.png to match.
    if (!selgame::HeroClash()) return true;
    if (always) return false;
    return g_drPlatLive ? g_drPlatNow == 0 : !PlatformsOn();
}

std::wstring g_gameDir;
SRWLOCK g_cfgLock = SRWLOCK_INIT;
std::string g_match;           // the custom stage chosen for the coming / current match (g_cfgLock)
std::string g_startFloorId;    // ... and the floor the stage selector's floor panel picked for it (g_cfgLock; 0 = floor 1, not remembered)
volatile LONG g_startFloor = 0;
// the applied stage's Hero Clash camera limits (party.cpp re-reads them during a fight: the editor's "Load in match"
// and a saved Max width / Stage width take effect at once)
volatile LONG g_liveSet = 0;
volatile float g_liveMaxW = 0.f, g_liveStageW = 0.f, g_liveStageC = 0.f, g_liveMinW = 0.f;
volatile bool g_liveRise = false;
volatile LONG g_gen = 1;       // bumped whenever the match's stage or its files change

constexpr int kSlots = 4;
constexpr size_t kHyperFlag = 0x3D50;     // a hyper background replaces the stage: leave that frame alone
constexpr float kCamDist = 812.f;         // the game's camera stands ~812 units in front of the fighters' plane
constexpr float kBackStep = 250.f;        // world z per layer number behind the fighters
constexpr float kFrontStep = 60.f;        // ... and in front of them (the camera is ~812 away)
// layer vertex marks in the offset colour's alpha byte (see GridQuad)
constexpr uint32_t kNoMoveLight = 0x01000000u, kNoShadow = 0x02000000u, kShadowFloor = 0x04000000u, kOccluder = 0x08000000u;   // kOccluder: over the floor (hides shadows behind it)
constexpr float kUnitsPerTexel = 2.2f;    // at the fighters' plane = the fighters' own pixel size in a match (measured 2026-12-05)
constexpr uint32_t kMaxTex = 2048;       // shared atlas pages
// One picture with a texture of its own (bigger than an atlas page) may be up to this; bigger is scaled down to fit.
// (TheSplitScreenGuy 2026-12-05: Titan's slow 3D-tumbling giant star is a 120-frame sheet of 348 px frames, 3828 x 3828.)
constexpr uint32_t kMaxPic = 4096;

std::wstring Widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }
std::wstring StagesDir() { return g_gameDir + L"\\party_stages\\custom"; }
bool ValidId(const std::string& s) {
    if (s.empty() || s.size() > 40) return false;
    for (char c : s) if (!(isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) return false;
    return true;
}
bool ValidFile(const std::string& s) {
    if (s.size() < 5 || s.size() > 64 || s[0] == '.') return false;
    for (char c : s) if (!(isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.')) return false;
    std::string ext = s.substr(s.size() - 4);
    for (auto& c : ext) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return (ext == ".png" || ext == ".wav") && s.find("..") == std::string::npos;   // pictures, sounds (stagesnd)
}
bool ReadFileAll(const std::wstring& p, std::string* out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"rb") || !f) return false;
    out->clear();
    char buf[65536];
    size_t k;
    while ((k = fread(buf, 1, sizeof(buf), f)) > 0 && out->size() < 64u * 1024 * 1024) out->append(buf, k);
    fclose(f);
    return true;
}

// ---- minimal JSON reader ---------------------------------------------------------------------------------
struct JVal {
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
    bool b = false; double n = 0; std::string s;
    std::vector<JVal> a; std::map<std::string, JVal> o;
    const JVal* get(const char* k) const { auto it = o.find(k); return t == Obj && it != o.end() ? &it->second : nullptr; }
    double num(const char* k, double d) const { const JVal* v = get(k); return v && v->t == Num ? v->n : d; }
    bool flag(const char* k, bool d) const { const JVal* v = get(k); return v && v->t == Bool ? v->b : d; }
    std::string str(const char* k, const char* d) const { const JVal* v = get(k); return v && v->t == Str ? v->s : d; }
};
struct JParser {
    const char* p; const char* e; int depth = 0;
    void ws() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++; }
    bool str(std::string* out) {
        if (p >= e || *p != '"') return false;
        p++;
        while (p < e && *p != '"') {
            if (*p == '\\' && p + 1 < e) {
                p++;
                char c = *p++;
                if (c == 'n') out->push_back('\n'); else if (c == 't') out->push_back('\t');
                else if (c == 'u' && p + 4 <= e) { unsigned v = strtoul(std::string(p, 4).c_str(), nullptr, 16); p += 4; out->push_back(v < 128 ? char(v) : '?'); }
                else out->push_back(c);
            } else out->push_back(*p++);
        }
        if (p >= e) return false;
        p++;
        return true;
    }
    bool val(JVal* v) {
        if (++depth > 32) return false;
        ws();
        if (p >= e) return false;
        bool ok = true;
        if (*p == '{') {
            v->t = JVal::Obj; p++; ws();
            if (p < e && *p == '}') { p++; }
            else for (;;) {
                ws(); std::string k;
                if (!str(&k)) { ok = false; break; }
                ws(); if (p >= e || *p != ':') { ok = false; break; } p++;
                if (!val(&v->o[k])) { ok = false; break; }
                ws(); if (p < e && *p == ',') { p++; continue; }
                if (p < e && *p == '}') { p++; break; }
                ok = false; break;
            }
        } else if (*p == '[') {
            v->t = JVal::Arr; p++; ws();
            if (p < e && *p == ']') { p++; }
            else for (;;) {
                v->a.emplace_back();
                if (!val(&v->a.back())) { ok = false; break; }
                ws(); if (p < e && *p == ',') { p++; continue; }
                if (p < e && *p == ']') { p++; break; }
                ok = false; break;
            }
        } else if (*p == '"') { v->t = JVal::Str; ok = str(&v->s); }
        else if (e - p >= 4 && !strncmp(p, "true", 4)) { v->t = JVal::Bool; v->b = true; p += 4; }
        else if (e - p >= 5 && !strncmp(p, "false", 5)) { v->t = JVal::Bool; p += 5; }
        else if (e - p >= 4 && !strncmp(p, "null", 4)) { p += 4; }
        else {
            char* end = nullptr;
            std::string num(p, size_t(std::min<ptrdiff_t>(e - p, 40)));
            v->t = JVal::Num; v->n = strtod(num.c_str(), &end);
            if (end == num.c_str()) ok = false;
            p += end - num.c_str();
        }
        depth--;
        return ok;
    }
};
bool ParseJson(const std::string& s, JVal* v) { JParser jp{s.data(), s.data() + s.size()}; return jp.val(v); }
uint32_t HexColor(const std::string& s, uint32_t d) {
    if (s.size() != 7 || s[0] != '#') return d;
    return uint32_t(strtoul(s.c_str() + 1, nullptr, 16)) & 0xFFFFFF;
}

// ---- stage definition -----------------------------------------------------------------------------------
// Model keyframes + parenting (TheSplitScreenGuy 2026-12-06): "keys": [{"t" s, "x", "y", "z", "yaw", "pitch", "roll", "scale",
// "ease": "smooth" | "linear" | "hold"}] (a missing value = the layer's own), "loop" s (the animation's length: after
// the last key it eases back to the first; <= the last key's time = no wrap, it starts over), "id" + "parent" (another
// model layer's id): the child follows the parent's motion (keys, spins, bob) around the parent's pivot, keeping where
// it was placed (its pose is relative to the parent's pose at time 0); its own keys / spins come on top.
struct MKey { float t = 0, x = 0, y = 0, z = 0, yaw = 0, pitch = 0, roll = 0, scale = 1, u = 0, v = 0; int ease = 0; };   // ease 0 smooth, 1 linear, 2 hold
// More animations of one layer (future-work item 32, TheSplitScreenGuy 2026-12-10): "anims": [{"name", "keys": [...] (as "keys"),
// "loop" s, "once"}]; a trigger's layer effect "anim": name swaps that one in (keys, loop, once) and restarts the
// layer's clock at the effect. Without one, "keys" / "loop" play as before (the main animation).
struct AnimDef { std::string name; std::vector<MKey> keys; float loop = 0; bool once = false; };
struct MPose {
    float depth = -3;
    float x = 0, y = 0, z = 0, scale = 1, yaw = 0, pitch = 0, roll = 0;
    float spinX = 0, spinY = 0, spinZ = 0, bob = 0, bobT = 4, bobPhase = 0, loop = 0;
    int clock = 0;   // "clock": "minute" (1) / "hour" (2): pitch + the hand's angle at the PC's local time (MvC2's Clock Tower)
    bool world = false;   // "worldPose": x / y / z / scale are world units (no depth correction k; decoded moving scenery)
    std::vector<MKey> keys;
    // (item 32) a parent's pose in a child's chain: src = the parent's layer index; t0 / once = its own clock once a
    // trigger restarted or swapped its animation (0: the child's clock); rest = its main animation at time 0, so a
    // swapped-in animation moves the child from where it was placed
    int src = -1; double t0 = 0; bool once = false, hasRest = false; MKey rest;
    // a trigger's "dx" / "dy" / "scale" now (stage units / factor; BuildFx), on top of the keys. 2026-12-15: models and
    // keyframed pictures ignored those effects in the game (Glitchlight's Bytewyrm never rose out of its lake)
    float fx = 0, fy = 0, fs = 1;
};
void SampleKeys(const MPose& p, double t, float o[9]);
struct LayerDef {
    std::string name, image;
    float depth = -1;   // (a float since 2026-12-07: -1.5 / 0.3 were cut to -1 / 0 -> -1, so 'in front' grass sat behind the fighters)
    float x = 0, y = 0, scale = 1, sx = 1, sy = 1, opacity = 1;   // sx / sy: stretch on top of scale
    bool flipX = false, flipY = false;   // a negative sx / sy = mirrored (2026-12-15: they were clamped to 0.02, so the contest stages' mirrored trees were thin lines in the game; the editor mirrored them)
    bool repeat = true, visible = true, shadows = false, shadowFloor = false, overFloor = false, isFloor = false, underFloor = false;   // underFloor: "Behind the floor" for real - drawn before the floor whatever its depth (TheSplitScreenGuy 2026-12-13: the Ice dolphins at -3.237 drew over the ice)   // isFloor: "floor" (drawn as the floor: see the draw order)   // shadowFloor: fighter shadows as on the floor (else as on a wall)   // overFloor: drawn after the floor
    bool noHaze = false;     // the stage haze leaves it alone (a sky picture: it is the distance)
    float shadowFoot = -1.f; // -2 = "auto" (the bottom of its solid pixels, column by column, 2026-12-13). "shadowFoot" (a "wall" layer): the picture row (from its bottom) where the painted floor meets it - the shadows bend there (TheSplitScreenGuy 2026-12-12); <= 0 = at its own depth
    bool behind = false;     // "behind": drawn with the back layers (behind the fighters) even at depth > 0 - it scrolls faster than the fighters (2026-12-12, MSH Hell's fire)
    bool floorCut = false;   // over the floor, but cut at the ground line at its own depth (nearer floor covers it)
    bool fxLight = false;    // special-move lights glow on it (atmos MoveLightsWorld)
    bool normals = false;    // auto normal map: relief lit by the stage lights and special moves (slope textures, EmitNormals)
    float normalStr = 1.f;   // its strength (0..3; 1 = as before)
    int normalLights = 0;    // the most lights its relief takes, the strongest (0 = all; 1 = cheapest; EmitNormals)
    bool noShake = false;    // a trigger's screen shake leaves it still (the ground under the fighters)
    bool atLanding = false;  // played by a "knockdown" trigger: x is from the fighter who went down (Cell().fireX)
    bool platAlways = false;   // (the stage's "platformsAlways")
    bool platform = false;   // "platform": fighters stand on its top edge (jump up onto it, crouch or walk off to drop; 2026-12-13). "platformTop": picture rows from its top down to the surface
    float platformTop = 0.f;
    bool platformOff = false;   // "platformOff": a platform that starts switched off (a trigger's "solid": true turns it on; 2026-12-16)
    bool noDrop = false;        // "noDrop" (TheSplitScreenGuy 2026-12-27, Tidebreak: "in case people accidentally fall through them"): double tap down doesn't drop through its platform
    bool sticky = false;        // "stickyEdges" (TheSplitScreenGuy 2026-12-26: "make a platform/wall/floor sticky so players can't just walk off an edge"): on its platform, boxes and pits' edges a hero stays unless it jumps or is hit
    struct Box { float x, y, w, h, rise; int kind = 0; float dmg = 10.f, push = 2.f, lift = 0.f; };   // kind 0 solid, 1 kill, 2 hurt   // rise: a tilted box (ramp), its right end is this much higher than its left end (the middle stays)
    bool boxesMove = false;     // "boxesMove" (TheSplitScreenGuy 2026-12-27: "are we able to animate the hurt boxes?"): and "moving platforms ... that also move the hero"): its platform and boxes go where the layer goes (keyframes, bob, scroll, spin, parents, triggers) and carry who stands on them; without it they stay where it was placed
    std::vector<Box> solids;   // "colliders" [[x, y, w, h], ...] (TheSplitScreenGuy 2026-12-26: "use boxes to build a collision thing, also making ceilings collidable"): solid boxes on the layer, x / y = the box's left / bottom from the picture's middle / bottom edge in picture pixels (a model: from its pivot, in model units). "platformOff" / "solid" switch them too
    float dropRate = 1.f;    // "dropRate": how far it moves when the floor breaks, x the stage's floorBreak "drop" (COTA Mojo World's sky 0.5)
    bool once = false;       // its animation plays once and holds the last frame (from the stage's start or a trigger's "play")
    bool additive = false;   // added to what is behind it (glows, fire, light): drawn with additive blending
    // animation (step 3b): the image is a sheet of `frames` equal frames, `cols` per row, left to right then down;
    // ms = each frame's time (the last one repeats for the rest). Auto-scroll in the fighters' pixels per second.
    int frames = 1, cols = 1;
    std::vector<int> ms;
    std::vector<uint16_t> order; int cells = 0;   // "order" / "cells": frame -> sheet cell (empty: frame f = cell f)
    struct CellBox { uint16_t x, y, w, h, ox, oy; };   // "boxes": a cell's place in the sheet + where it sits in the frame
    std::vector<CellBox> boxes; int boxW = 0, boxH = 0;   // (empty: the grid) boxW / boxH = "frameW" / "frameH"
    float scrollX = 0, scrollY = 0;
    float repShiftX = 0, repShiftY = 0;   // "repeatShiftX / Y": where the repeated copies start, in picture pixels (TheSplitScreenGuy 2026-12-18)
    bool repeatY = false;
    // gapX (2026-12-06, for Ashen Crown's troll: a 4096 x 4096 sheet of mostly empty 2048-wide frames became a small
    // one): empty picture pixels between repeated copies, so a small walker can scroll across a wide stretch
    float gapX = 0;
    // motion / colour (TheSplitScreenGuy 2026-12-05, for the showcase stage): bob = up / down float (fighters' pixels, period in
    // seconds, phase 0..1), angle / spin (degrees, degrees per second; around the picture's centre), tint (#rrggbb
    // multiplied in) and brightness (0..1)
    float bob = 0, bobT = 4, bobPhase = 0, bobFrom = 0, angle = 0, spin = 0, bright = 1;
    float extrude = 0, extrudeShade = 0.55f;   // thickness (fighters' pixels, extruded backwards) and its sides' brightness
    bool extrudeSmooth = false;                // many thin slices (smooth sides) instead of <= 16 (stepped look)
    // tilt (TheSplitScreenGuy 2026-12-06 "maybe we could add a floor option"): degrees -90..90, hinged on the picture's top edge
    // (at y + height, at its depth): + swings the bottom toward the camera, 90 = lying flat with its top as the far
    // edge (a floor / river coming toward the fighters; it still sorts at its own depth = its far edge)
    float tilt = 0;
    uint32_t tint = 0xFFFFFF;
    // "video" (2026-12-24, videolayer.h): a Motion-JPEG .avi in the stage folder shown in place of the picture; "image" stays as
    // the still for a film that can't play and sets the layer's size (no image: the film's first frame). "videoLoop",
    // "videoSpeed", "videoStart", "videoLoopFrom" / "videoLoopTo" (seconds).
    std::string video; videolayer::Options videoOpt;
    // 3D model layer (TheSplitScreenGuy 2026-12-06): "model" = an OBJ file in the stage folder (v [r g b], vt, vn, f), "image" =
    // its texture (optional: white). Placed at the layer's depth + "z" (world units), x / y at the fighters' scale like
    // a picture, "scale" = world units per model unit at the fighters' plane (sized like a picture: farther = bigger
    // in the world, the same on screen). yaw / pitch / roll (degrees) + spinX / spin (= around y) / spinZ (degrees per
    // second); "light" 0..1 = how much the stage lights shade it at run time (0 = its own colours only);
    // "twoSided" draws back faces too; "depthTest" (default on) hides its own far parts behind its near ones.
    // "normalMap" (tangent space, OpenGL style: green up) or "heightMap" (brightness = height, "bump" = strength):
    // the bumps' light (key / ambient, against the surface's own normal) is baked into the texture per texel at load,
    // for the model's own yaw / pitch / roll; the surface's light comes per vertex at run time as without a map.
    std::string model, normalMap, heightMap;
    float bump = 1;
    float z = 0, yaw = 0, pitch = 0, roll = 0, spinX = 0, spinZ = 0, light = 0.5f;
    bool twoSided = false, depthTest = true;
    std::string id, parent;   // keyframes + parenting (see MKey)
    std::vector<MKey> keys;
    std::vector<AnimDef> anims;   // more animations, swapped in by triggers (AnimDef)
    float loop = 0;
    int clock = 0;   // "clock": "minute" (1) / "hour" (2) - see MPose
    bool worldPose = false;   // "worldPose" - see MPose
    bool poseBlend = false;   // "poseBlend": the shapes ("poses", same vertices) blend into each other (decoded aurora sway)
    // surface motion (2026-12-08, the decoded Cave (Lava)'s lava: FUN_14064cb20 sets every lava vertex's y to
    // 10 sin(frame + 30 n) degrees - 53.6 and slides v by 0.0005 a frame): "wave" = a model-space y bob of each
    // vertex (amplitude, units), "waveT" its period (s), "waveStep" degrees between OBJ vertex n and n + 1 (a
    // bubbling surface; 0 = all together); "uvScrollU" / "uvScrollV" = texture repeats per second. A model whose
    // uvs leave 0..1 (or scroll) tiles its picture.
    float wave = 0, waveT = 6, waveStep = 30, uvScrollU = 0, uvScrollV = 0;
    bool keySlide = false;   // a keyframe with "slideU" / "slideV" (model layers)
    // a model's stretch along its own x / y / z (TheSplitScreenGuy 2026-12-08), on top of "scale"; children don't inherit it
    float scaleX = 1, scaleY = 1, scaleZ = 1;
    // more shapes of one model (2026-12-08, Cave (Lava)'s bats: 3 wing poses): "poses": [more OBJ files], shown in turn
    // after "model", each for "poseMs" (a list, one per shape incl. the first; the last value repeats; default 100)
    std::vector<std::string> poses; std::vector<int> poseMs;
    // brightness pulse (Cave (Lava)'s glow cracks: FUN_14064cf20 colour = 0.25 sin + 0.25): x (1 - pulse) .. 1 on a sine,
    // "pulseT" s a cycle, "pulsePhase" 0..1 where it starts
    float pulse = 0, pulseT = 1, pulsePhase = 0;
    float pulsePow = 1;   // "pulsePow" (2026-12-12, Training's travelling light): the sine raised to this power = a narrower crest
    // Hero Clash zoom growth (2026-12-10, the decoded built-in stages: atmos.cpp kSkyRules / the airship's skyFix as a
    // layer field): while the view is zoomed out the layer grows by k = max(1, zoom x "zoomGrow") about the model-space
    // point "zoomGrowX" / "zoomGrowY" (x and y only); "zoomGrowZ": true = all three axes about the model origin with x / z
    // widened up to "zoomGrowWide" more at full zoom-out, about (zoomGrowX, zoomGrowY, "zoomGrowAtZ") (the glacier aurora;
    // scaled by its stage's auroraSize).
    // "zoomDark" #rrggbb (+ "zoomDarkFrom" / "zoomDarkTo", model y): vertices fade towards it by their height, times
    // how far the growth has gone (the glacier's darker upper sky).
    float zoomGrow = 0, zoomGrowX = 0, zoomGrowY = 0, zoomGrowAtZ = 0, zoomGrowWide = 1, zoomDarkFrom = 0, zoomDarkTo = 0;
    bool zoomGrowZ = false; int zoomDark = -1;
};
// Stage triggers (TheSplitScreenGuy 2026-12-07: "the tree catches fire"): "triggers": [{"name", "when", "value", "of", "need",
// "every", "off", "effects": [...]}]. when:
//   "start"  = value seconds after the round starts (the fight, not the intro); with "phase" = a loop's length in seconds
//              (2026-12-24, Bullet Train): at the round start, as if fired at the last moment the stage's own clock was
//              value seconds into that loop - for effects in step with a looping ride that keeps moving through the intro
//   "fight"  = the fight is value % over: the most damage one team has taken, of its 3 characters' health at the
//              start (100 = a team KO'd; TheSplitScreenGuy 2026-12-07: matches end long before the timer runs low)
//   "timer"  = the time left falls to value % of the round's starting time (only while the fight runs)
//   "ko"     = the value-th KO of the round (every: each KO)
//   "hyper"  = the value-th hyper of the round (every: each one)
//   "after"  = value seconds after the trigger named "of" fired
//   "random" = about every value seconds while the fight runs (0.5 .. 1.5 x value apart)
//   "knockdown" = a fighter is knocked down and hits the floor (the game's flag S+0x32533, set by the landing burst
//              FUN_140745470, cleared every frame; MvC2 Cave (Lava)'s statue eyes); every: again on each one at
//              least value seconds after the last fire (the eyes: 3, the length of their fade)
//   "camera" = the Hero Clash camera's centre crosses x = value (stage units, may be negative) going "dir" ("right" /
//              "left"; TheSplitScreenGuy 2026-12-11, COTA Samurai Shrine: the ninjas jump in smoke to the side the camera pans to);
//              every: on each crossing; with "of" = again only once that trigger has fired since (two triggers that
//              take turns: jump right / jump left)
//   "end"    = the round is decided (TheSplitScreenGuy 2026-12-13, COTA Genosha: the background Sentinel flies away when Sentinel wins,
//              malfunctions when it loses): Versus = a team all KO'd (or time over: the team with less of its health
//              left loses), Hero Clash = one hero has health / lives left. "who" = an MvC2 character id (Sentinel
//              0x34 = 52; -1 / none = anyone), "result" "win" / "lose" = that character among the winners / losers.
//   "manual" = only from the editor's Fire button
//   "near" {"x", "r"} on "hyper" / "knockdown" (2026-12-13, COTA Samurai Shrine's breakables): only when a fighter is
//              within r (world units) of x - hyper: any fighter in play while the hyper runs, once per hyper (value is
//              then not a count); knockdown: the fighter who went down; + "layer": x is from that layer's x now (keys)
// "group" = this trigger is one of a set of choices (usually "off"); "pick" = a group's name: when this trigger fires it
// also fires one random member of that group, never the member that fired last (2026-12-12, COTA Danger Room: a
// "start" picker = the intro's scene roulette, a "knockdown" picker with every / value 5 = a new scene on knockdowns).
// "need" = another trigger's name that must have fired first; "off" = not by itself (Fire still works). Every trigger
// is re-armed when a new round's timer comes up. Effects (each with an envelope "delay" / "in" / "hold" / "out" in
// seconds, hold -1 = stays until the round ends; the value goes from the stage's own to the effect's):
//   {"target":"layer", "layer": name ("name*" = every layer whose name starts so), "opacity" (0..1), "tint" #rrggbb,
//    "bright" (x), "scale" (x), "dx" / "dy" (fighters' pixels), "play" (its animation starts over at the effect),
//    "streak" (0..1, 2026-12-12: COTA Danger Room's scene wipe - the picture drawn as thin rows, each shifted and stretched
//    sideways by a random amount that changes every 50 ms, some rows dropped; 1 = torn apart), "solid" (true / false: a
//    "platform" layer can / can't be stood on from the effect's "delay" on, until the round ends; 2026-12-16)}
//   {"target":"light", "light" (1-based), "color", "intensity", "radius"}
//   {"target":"haze", "color", "amount"}   {"target":"sky", "color"} (the clear colour)
//   {"target":"gfx", "amount" (0..1: the stage's effects kit - rain, petals, snow ... - fades towards it; 2026-12-12), "red" (0..1: the "pools" kit's green mist turns red; 2026-12-26)}
//   {"target":"shake", "amount" (fighters' pixels)}   {"target":"flash", "color", "amount", "front", "add"}
//   {"target":"shadow", "angle", "height", "dark", "flicker" (0..1: the light wavers like a fire)} (the fighters' shadows; "shadow" below)
//   {"target":"fighters", "color", "amount" (0..1 towards the colour), "glow" (0..1 brighter)} (the fighters' tint; "fighterTint")
//   {"target":"gravity", "amount" (0.2 .. 2: x MvC2's own, 0.6 = floaty; Hero Clash / Boss Clash only; 2026-12-30)}
//   {"target":"sound", "file" (a .wav in the stage's folder), "volume" (x the game's effect volume, 0..2), "pan" (-1..1),
//    "loop"}: once at the effect's start ("delay" after the fire), or a loop whose volume follows the envelope - loops of one
//    file combine like the other effects (in fire order, each moves it towards its volume), starting from the stage's
//    "ambient" {"file", "volume"} loop if that is the same file (stagesnd.cpp)
constexpr int kMaxTrig = 64;
enum { kFOpacity = 1, kFBright = 2, kFScale = 4, kFDx = 8, kFDy = 16, kFColor = 32, kFAmount = 64, kFIntensity = 128, kFRadius = 256,
       kFAngle = 512, kFHeight = 1024, kFDark = 2048, kFFlicker = 4096, kFGlow = 8192, kFStreak = 16384 };
struct FxDef {
    int kind = 0;                 // 0 layer, 1 light, 2 haze, 3 sky, 4 shake, 5 flash, 6 shadow, 7 fighters, 8 sound, 9 gfx, 10 gravity
    std::string layer;            // kind 0
    std::vector<int> srcs;        // kind 0: the matching layers (stage.json indices; Apply)
    int light = 0;                // kind 1 (0-based)
    uint32_t has = 0;             // kF*: what it changes
    float opacity = 1, bright = 1, scale = 1, dx = 0, dy = 0, amount = 0, intensity = 1, radius = 600;
    float streak = 0;             // kind 0
    float angle = 0, height = 30, dark = 1, flicker = 0;   // kind 6
    float glow = 0;                                         // kind 7
    std::string file; float volume = 1, pan = 0; bool loop = false;   // kind 8
    uint32_t color = 0xFFFFFF;
    bool play = false, front = false, add = false;
    // "playFrames": start only the layer's frame animation (its keys go on with their own clock; TheSplitScreenGuy 2026-12-13,
    // COTA Savage Land: the triceratops comes out of the bush on a super while the bush still rides past)
    bool playFrames = false;
    std::string anim;             // kind 0: swap in this animation of the layer ("anims") and start it
    int solid = -1;               // kind 0 "solid": a platform layer switched on (1) / off (0) from the effect's delay on (-1 = no change)
    float delay = 0, in = 500, hold = -1, out = 500;   // ms (hold < 0 = stays)
};
struct TrigDef {
    std::string name, of, need;
    std::string group, pick;      // "group": one of a set of choices; "pick": firing this fires a random member of that
                                  // group instead of the last one fired (FireTrig; COTA Danger Room's scenes, 2026-12-12)
    int when = 0;                 // 0 manual, 1 start, 2 timer, 3 ko, 4 hyper, 5 after, 6 random, 7 fight, 8 knockdown, 9 camera, 10 round end
    int who = -1, result = 0;     // round end: MvC2 character id (-1 any) that must be among the winners (result 1) / losers (2) / either (0)
    int dir = 1;                  // camera: +1 crossing to the right, -1 to the left
    float nearX = 0, nearR = 0;   // hyper / knockdown "near": {"x", "r"} (fighters' world x; r 0 = anywhere): only when a
                                  // fighter is that close (hyper: any fighter while it runs; knockdown: the one who went down)
    std::string nearLayer;        // ... "layer": x is that layer's x now (its keys; a walking figure) + "x"
    int nearSrc = -1;             // (Apply)
    float value = 0;
    double phase = 0;             // start: the loop (s) it keeps step with (0 = none)
    bool every = false, off = false;
    int ofIdx = -1, needIdx = -1; // (Apply)
    std::vector<FxDef> fx;
};
struct StageDef {
    std::string name;
    std::vector<TrigDef> triggers;
    int base = 0x0B;
    uint32_t bg = 0xFFFFFF;
    int floorStyle = 1;          // 0 none, 1 perspective, 2 flat
    uint32_t floorColor = 0xC8C8C8;
    std::string floorImage;
    float floorTile = 384.f;
    float floorFar = 0.f;        // the floor's far edge as a layer depth (< 0); 0 = the farthest layer (TheSplitScreenGuy 2026-12-06: a deck ends at its railing)
    std::string music;           // music::Track::file ("" = the base stage's music)
    int plays = 0;               // kPlays*: "plays" = "both" | "regular" | "heroclash"
    uint64_t tabs = 0;           // bit per tab id (TabId): the selector tabs it shows in ("tabs"; default CUSTOM)
    bool disabled = false;       // "disabled": true = left out of the game's stage selector (editor stage card menu, TheSplitScreenGuy 2026-12-09)
    float minWidth = 0.f;        // Hero Clash: the closest view ("minWidth"; 0 = the usual 1.7x = 1088)
    float maxWidth = 0.f;        // Hero Clash: the widest view, fighters' pixels ("maxWidth"; 0 = the usual 3x = 1920)
    float stageWidth = 0.f;      // Hero Clash: how far the camera + fighters travel, centred ("stageWidth"; 0 = the widest view)
    std::vector<float> spawns;   // "spawns" [[x, y], ...] (x, y pairs; TheSplitScreenGuy 2026-12-26: "a way for the editor to set spawn points, minimum 6"): Hero Clash start places of P1..P6, all of them for new lives
    int noFloorFrom = 0;         // "noFloorFrom": n = with a breaking floor, no ground from floor n on (2026-12-27: "a ground break, then the next floor has the void areas"); 0 = "noFloor" doesn't count there
    std::vector<uint8_t> spawnFloor;   // each spawn point's floor ([x, y, floor]); 0 = not given
    float cueStart = 0.f, cueLoop = 0.f;   // "musicSync": [start, loop] (music.h SetCue); loop 0 = none
    bool camRise = false;        // "cameraRise": Hero Clash's camera goes up with the fighters (party.cpp RiseWant)
    bool platAlways = false;     // "platformsAlways": the PLATFORMS settings don't turn its platforms off (PlatformsHidden)
    bool noArcade = false;       // "arcade": false = Arcade never puts a match here (TheSplitScreenGuy 2026-12-27, the museum map)
    bool noFloor = false;        // "noFloor": nothing to stand on but platforms and collision boxes, whoever falls is K.O.'d (TheSplitScreenGuy 2026-12-26: "a floating platform stage"); Hero Clash only, not with a breaking floor
    float stageCenter = 0.f;     // ... around this x ("stageCenter", TheSplitScreenGuy 2026-12-12: shift the travel, e.g. The Deep's elevator door; panning stages only)
    std::vector<LayerDef> layers;
    // stage-wide haze (TheSplitScreenGuy 2026-12-06: the stages looked like "painted backgrounds"): everything behind the fighters
    // fades towards a colour with distance - "haze": {"color", "amount" 0..1, "from" / "to" = layer depths}
    float hazeAmt = 0.f, hazeFrom = -2.f, hazeTo = -30.f;
    uint32_t hazeColor = 0xC8B4C8;
    // the fighters' shadows (TheSplitScreenGuy 2026-12-07: the great tree is the light, so the shadows should come towards the camera):
    // "shadow": {"angle" (where the light is, seen from above: 0 = in front of the fighters, 90 = left, 180 = behind them,
    // 270 = right), "height" (degrees above the floor: low = long shadows), "dark" (x the usual darkness)}; missing = the
    // global light (about angle 24, height 27). Projected shadows (shadow.cpp style 2) and flat ones alike.
    bool shSet = false; float shAngle = 24.f, shHeight = 27.f, shDark = 1.f;
    // the sun turns with a moving model (future-work item 35, 2026-12-10: the decoded River Raft / Glacier, as shadow.cpp's
    // built-in follow): "shadow": {"follow": a model layer's id (or name), "sun": [x, y, z]} = the light's travel direction
    // in that model's own space (the decoded scenery = the game's scenery space: shadow.cpp kSunLocal); without "sun" the
    // angle / height light at the model's rest pose. party.ini [gfx] shadowFollow 0 = still, 2 = kept behind the fighters.
    std::string shFollow; bool shSunSet = false; float shSun[3] = {0, -1, 0};
    // the fighters' tint (TheSplitScreenGuy 2026-12-07: they should take on the stage's light): "fighterTint": {"color", "amount" 0..1
    // (how far towards the colour), "glow" 0..1 (brighter)}; shaderfx draws it over the fighters
    uint32_t ftColor = 0xFFFFFF; float ftAmount = 0.f, ftGlow = 0.f;
    // a sound looping through the whole match: "ambient": {"file", "volume"} (wind, birds, a crowd)
    std::string ambFile; float ambVol = 0.f;
    // lighting and effects (2026-12-05): "gfx": {"kit", and stagecfg's keys}; "lights" (stagelight objects)
    int kit = -1;                // the built-in stage whose atmosphere effects it borrows (-1 none)
    int cfg[stagecfg::kKeys];    // -1 = the global setting
    std::vector<stagelight::Light> lights;
    // point lights attached to a layer (TheSplitScreenGuy 2026-12-05): "anchor" = the layer's name, "ax" / "ay" = the point on its
    // picture (fighters' pixels from the picture's centre, before its scale / stretch / turn; y up)
    struct Anchor { int light; std::string layer; float ax, ay; };
    std::vector<Anchor> anchors;
    // Danger Room (future-work item 26, 2026-12-10): a playlist stage. "cycle": {"home": stage id shown between the
    // others, "stages": [ids] (missing / empty = every custom stage on the selector), "seconds": time each one shows}.
    // In a match the room switches between them with a hologram transition; they all run on this stage's "base".
    // Live reflections (future-work item 28, 2026-12-10): the fighters mirrored in the floor / water below them.
    // "reflection": {"amount" 0..1 (opacity at the feet), "color" (tint), "fade" (how far down it fades, fighters'
    // pixels), "ripple" 0..1 (water wobble), "squash" (vertical scale of the mirror image, default 0.4: MvC2's camera keeps the
    // floor at the bottom edge of the screen, so a full-size mirror image would fall off screen - squashed it reads as a
    // wet floor seen at a low angle)}
    float rfAmt = 0.f, rfFade = 220.f, rfRipple = 0.f, rfSquash = 0.4f;
    uint32_t rfColor = 0xB0C8E0;
    bool cycle = false;
    std::string cycleHome;
    std::vector<std::string> cycleList;
    float cycleSecs = 25.f;
    bool cycleRandom = false;   // "random": true = a new wait of 10..30 s before every switch (TheSplitScreenGuy 2026-12-10)
    float cycleFade = 0.6f;     // "fade": seconds the hologram takes to come up (it goes away in ~1.3x that)
    // Breaking floor (TheSplitScreenGuy 2026-12-13, COTA Mojo World: "if you do a lot of throws the ground breaks and the fighters fall
    // onto new ground"; the arcade's ground object 0x718E2): "floorBreak": {"hits" (hard landings - throws, knockdowns -
    // per break, default 2), "breaks" (breaks a round, 3; old name "floors"), "drop" (world units the stage moves per break: the floors' spacing
    // in the pictures, 1024 arcade px x 2.2 x scale), "lift" (world units the fighters are lifted at the break; MvC2's own
    // gravity drops them, default 900), "gap" (seconds between two counted landings, 0.8), "wait" (seconds the break waits
    // for nobody to be lying on the floor, 3), "fallGravity" (the fighters' gravity while they fall, x MvC2's own: 0.45 =
    // a fall ~1.5x as long; TheSplitScreenGuy 2026-12-13: "the falling seems too fast")}. Layers move by drop x their "dropRate". Triggers it fires by name (if the
    // stage has them; usually "off"): "Floor crack <floor>-<hit>", "Floor break <floor>", "Floor landed <floor>".
    // Hero Clash only (its camera follows the fall); a new round starts on the top floor again.
    // Opt-in (TheSplitScreenGuy 2026-12-16; stages made before then fake these and stay as they are): "moveModels": true = 3D models
    // move with the break like pictures (drop x their "dropRate"; a child model rides its top parent), "repeatYPerFloor":
    // true = a "repeatY" picture fills only its own floor's height (drop x its rate, upward from where it is placed)
    // instead of the whole view, so it no longer shows on the other floors. "movePlatforms": true (2026-12-16, r4-04
    // Squarewood Dig) = "platform" layers move up with the floors too (drop x their "dropRate"), so each floor can have
    // its own ledges; while the fighters fall there are none.
    bool fbOn = false; int fbHits = 2, fbHitsClash = 2, fbFloors = 3; float fbDrop = 3379.2f, fbLift = 900.f, fbGap = 0.8f, fbWait = 3.f, fbGrav = 0.45f;
    bool fbModels = false, fbRepeatY = false, fbPlatforms = false;
};
// "gfx" "kit" names -> the stage id whose effects (atmos.cpp) are drawn
const struct { const char* name; int stage; } kKits[] = {{"lava", 0x0E}, {"pools", 0x08}, {"cave", 0x05}, {"sunset", 0x01},
    {"sand", 0x0A}, {"petals", 0x0D}, {"storm", 0x00}, {"night", 0x09}, {"snow", 0x07}};
const char* kCfgNames[stagecfg::kKeys] = {"fx", "fxStrength", "light", "lightStrength", "fighterLight", "rimStyle", "normalSmooth",
                                          "shade", "reflect", "auroraSize"};
bool ParseStage(const std::string& text, StageDef* d) {
    JVal j;
    if (!ParseJson(text, &j) || j.t != JVal::Obj) return false;
    d->name = j.str("name", "");
    d->base = int(j.num("base", 0x0B));
    d->bg = HexColor(j.str("bg", "#ffffff"), 0xFFFFFF);
    d->music = j.str("music", "");
    if (const JVal* q = j.get("musicSync"); q && q->t == JVal::Arr && q->a.size() >= 2 && q->a[0].t == JVal::Num && q->a[1].t == JVal::Num) {
        d->cueStart = float(std::max(0.0, std::min(600.0, q->a[0].n))); d->cueLoop = float(std::max(0.0, std::min(1200.0, q->a[1].n)));
    }
    {
        const std::string p = j.str("plays", "both");
        d->plays = p == "regular" ? kPlaysRegular : p == "heroclash" ? kPlaysClash : kPlaysBoth;
    }
    {   // "tabs": the stage selector tabs it shows in (any name: custom tabs, TheSplitScreenGuy 2026-12-17); missing = CUSTOM
        d->tabs = 0;   // (MVC2: after the game's own stages, TheSplitScreenGuy 2026-12-10)
        if (const JVal* ts = j.get("tabs"); ts && ts->t == JVal::Arr)
            for (const JVal& t : ts->a)
                if (t.t == JVal::Str)
                    if (const int id = TabId(t.s); id >= 0 && id != kTabReserved) d->tabs |= 1ull << id;
        if (!d->tabs) d->tabs = 1ull << kTabCustom;
    }
    // (TheSplitScreenGuy 2026-12-09: small stages - a converted arcade screen like Psylocke's - show their edges when Hero Clash
    //  zooms out: the camera zooms out at most this far and the arena walls follow)
    d->minWidth = float(std::max(0.0, std::min(3200.0, j.num("minWidth", 0))));
    d->maxWidth = float(std::max(0.0, std::min(3200.0, j.num("maxWidth", 0))));   // (over 1920 since 2026-12-23: the camera zooms out past 3x, party.cpp kZoomWide)
    d->disabled = j.flag("disabled", false);
    if (const JVal* c = j.get("cycle"); c && c->t == JVal::Obj) {
        d->cycle = true;
        d->cycleHome = c->str("home", "");
        d->cycleSecs = float(std::max(5.0, std::min(600.0, c->num("seconds", 25))));
        d->cycleRandom = c->flag("random", false);
        d->cycleFade = float(std::max(0.2, std::min(3.0, c->num("fade", 0.6))));
        if (const JVal* ls = c->get("stages"); ls && ls->t == JVal::Arr)
            for (const JVal& v : ls->a) if (v.t == JVal::Str && ValidId(v.s)) d->cycleList.push_back(v.s);
    }
    d->noFloor = j.flag("noFloor", false);
    d->noArcade = !j.flag("arcade", true);
    d->platAlways = j.flag("platformsAlways", false);
    d->camRise = j.flag("cameraRise", false);
    d->noFloorFrom = int(std::max(0.0, std::min(40.0, j.num("noFloorFrom", 0))));
    d->stageWidth = float(std::max(0.0, std::min(8000.0, j.num("stageWidth", 0))));
    if (const JVal* sp = j.get("spawns"); sp && sp->t == JVal::Arr && sp->a.size() >= 6)
        for (const JVal& q : sp->a) {
            if (q.t != JVal::Arr || q.a.size() < 2 || q.a[0].t != JVal::Num || q.a[1].t != JVal::Num || d->spawns.size() >= 128) { d->spawns.clear(); d->spawnFloor.clear(); break; }
            d->spawnFloor.push_back(q.a.size() > 2 && q.a[2].t == JVal::Num ? uint8_t(std::max(0.0, std::min(40.0, q.a[2].n))) : uint8_t(0));
            d->spawns.push_back(float(std::max(-4000.0, std::min(4000.0, q.a[0].n)))); d->spawns.push_back(float(std::max(0.0, std::min(4000.0, q.a[1].n))));
        }
    d->stageCenter = float(std::max(-4000.0, std::min(4000.0, j.num("stageCenter", 0))));
    for (int& c : d->cfg) c = -1;
    if (const JVal* g = j.get("gfx"); g && g->t == JVal::Obj) {
        const std::string kit = g->str("kit", "none");
        for (const auto& k : kKits) if (kit == k.name) d->kit = k.stage;
        for (int k = 0; k < stagecfg::kKeys; k++) {
            const double v = g->num(kCfgNames[k], -1);
            d->cfg[k] = v < 0 ? -1 : int(std::min(200.0, v));
        }
    }
    stagelight::ParseLights(text, &d->lights);
    if (const JVal* ls = j.get("lights"); ls && ls->t == JVal::Arr) {   // (counted as ParseLights keeps them)
        int idx = 0;
        for (const JVal& l : ls->a) {
            if (l.t != JVal::Obj || idx >= int(d->lights.size())) continue;
            const std::string ty = l.str("type", "");
            if (ty != "key" && ty != "point" && ty != "floor" && ty != "ambient") continue;
            const std::string an = l.str("anchor", "");
            if (ty == "point" && !an.empty()) d->anchors.push_back({idx, an, float(l.num("ax", 0)), float(l.num("ay", 0))});
            idx++;
        }
    }
    if (const JVal* f = j.get("floor")) {
        std::string st = f->str("style", "perspective");
        d->floorStyle = st == "none" ? 0 : st == "flat" ? 2 : 1;
        d->floorColor = HexColor(f->str("color", "#c8c8c8"), 0xC8C8C8);
        d->floorImage = f->str("image", "");
        d->floorTile = float(std::max(32.0, std::min(4096.0, f->num("tile", 384))));
        d->floorFar = float(std::min(0.0, f->num("far", 0)));
    }
    if (const JVal* hz = j.get("haze"); hz && hz->t == JVal::Obj) {
        d->hazeAmt = float(std::max(0.0, std::min(1.0, hz->num("amount", 0))));
        d->hazeColor = HexColor(hz->str("color", "#c8b4c8"), 0xC8B4C8);
        d->hazeFrom = float(std::min(0.0, hz->num("from", -2)));
        d->hazeTo = float(std::min(double(d->hazeFrom) - 0.5, hz->num("to", -30)));
    }
    if (const JVal* sh = j.get("shadow"); sh && sh->t == JVal::Obj) {
        d->shSet = true;
        d->shAngle = float(sh->num("angle", 24));
        d->shHeight = float(std::max(5.0, std::min(89.0, sh->num("height", 27))));
        d->shDark = float(std::max(0.0, std::min(3.0, sh->num("dark", 1))));
        d->shFollow = sh->str("follow", "");
        if (const JVal* sv = sh->get("sun"); sv && sv->t == JVal::Arr && sv->a.size() == 3) {
            for (int q = 0; q < 3; q++) d->shSun[q] = sv->a[size_t(q)].t == JVal::Num ? float(sv->a[size_t(q)].n) : 0.f;
            d->shSunSet = true;
        }
    }
    if (const JVal* am = j.get("ambient"); am && am->t == JVal::Obj) {
        d->ambFile = am->str("file", "");
        d->ambVol = float(std::max(0.0, std::min(2.0, am->num("volume", 0.5))));
    }
    if (const JVal* fb = j.get("floorBreak"); fb && fb->t == JVal::Obj) {
        d->fbOn = true;
        d->fbHits = int(std::max(1.0, std::min(20.0, fb->num("hits", 2))));
        d->fbHitsClash = int(std::max(1.0, std::min(30.0, fb->num("hitsClash", d->fbHits))));   // Hero Clash: more fighters land more often
        // "breaks" (2026-12-21; the old name "floors" is still read: it always counted breaks, not floors - 2 = three floors)
        d->fbFloors = int(std::max(1.0, std::min(10.0, fb->num("breaks", fb->num("floors", 3)))));
        d->fbDrop = float(std::max(10.0, std::min(50000.0, fb->num("drop", 3379.2))));
        d->fbLift = float(std::max(50.0, std::min(5000.0, fb->num("lift", 900))));
        d->fbGap = float(std::max(0.0, std::min(10.0, fb->num("gap", 0.8))));
        d->fbWait = float(std::max(0.0, std::min(20.0, fb->num("wait", 3))));
            d->fbGrav = float(std::max(0.05, std::min(1.0, fb->num("fallGravity", 0.45))));
        d->fbModels = fb->flag("moveModels", false);
        d->fbRepeatY = fb->flag("repeatYPerFloor", false);
        d->fbPlatforms = fb->flag("movePlatforms", false);
    }
    if (const JVal* rf = j.get("reflection"); rf && rf->t == JVal::Obj) {
        d->rfAmt = float(std::max(0.0, std::min(1.0, rf->num("amount", 0.35))));
        d->rfColor = HexColor(rf->str("color", "#b0c8e0"), 0xB0C8E0);
        d->rfFade = float(std::max(20.0, std::min(2000.0, rf->num("fade", 220))));
        d->rfRipple = float(std::max(0.0, std::min(1.0, rf->num("ripple", 0.3))));
        d->rfSquash = float(std::max(0.1, std::min(2.0, rf->num("squash", 0.4))));
    }
    if (const JVal* ft = j.get("fighterTint"); ft && ft->t == JVal::Obj) {
        d->ftColor = HexColor(ft->str("color", "#ffffff"), 0xFFFFFF);
        d->ftAmount = float(std::max(0.0, std::min(1.0, ft->num("amount", 0))));
        d->ftGlow = float(std::max(0.0, std::min(1.0, ft->num("glow", 0))));
    }
    if (const JVal* ts = j.get("triggers"); ts && ts->t == JVal::Arr)
        for (const JVal& t : ts->a) {
            if (t.t != JVal::Obj) continue;
            if (int(d->triggers.size()) >= kMaxTrig) { Logf("customstage: only the first %d triggers are used", kMaxTrig); break; }
            TrigDef T;
            T.name = t.str("name", ""); T.of = t.str("of", ""); T.need = t.str("need", "");
            T.group = t.str("group", ""); T.pick = t.str("pick", "");
            const std::string w = t.str("when", "manual");
            T.when = w == "start" ? 1 : w == "timer" ? 2 : w == "ko" ? 3 : w == "hyper" ? 4 : w == "after" ? 5 : w == "random" ? 6 : w == "fight" ? 7 : w == "knockdown" ? 8 : w == "camera" ? 9 : w == "end" ? 10 : 0;
            if (T.when == 10) { T.who = int(std::max(-1.0, std::min(double(0x3A), t.num("who", -1)))); const std::string r = t.str("result", ""); T.result = r == "win" ? 1 : r == "lose" ? 2 : 0; }
            T.value = float(std::max(0.0, std::min(100000.0, t.num("value", 0))));
            if (T.when == 1) T.phase = std::max(0.0, std::min(3600.0, t.num("phase", 0)));
            if (T.when == 9) { T.value = float(std::max(-100000.0, std::min(100000.0, t.num("value", 0)))); T.dir = t.str("dir", "right") == "left" ? -1 : 1; }
            T.every = t.flag("every", false); T.off = t.flag("off", false);
            if (const JVal* nr = t.get("near"); nr && nr->t == JVal::Obj && (T.when == 4 || T.when == 8)) {
                T.nearX = float(std::max(-100000.0, std::min(100000.0, nr->num("x", 0))));
                T.nearR = float(std::max(0.0, std::min(100000.0, nr->num("r", 0))));
                T.nearLayer = nr->str("layer", "");
            }
            if (const JVal* fs = t.get("effects"); fs && fs->t == JVal::Arr)
                for (const JVal& f : fs->a) {
                    if (f.t != JVal::Obj || T.fx.size() >= 32) continue;
                    FxDef F;
                    const std::string tg = f.str("target", "layer");
                    F.kind = tg == "light" ? 1 : tg == "haze" ? 2 : tg == "sky" ? 3 : tg == "shake" ? 4 : tg == "flash" ? 5 : tg == "shadow" ? 6 : tg == "fighters" ? 7 : tg == "sound" ? 8 : tg == "gfx" ? 9 : tg == "gravity" ? 10 : 0;
                    F.layer = f.str("layer", "");
                    F.light = int(f.num("light", 1)) - 1;
                    auto num = [&](const char* k, uint32_t bit, float* v, double lo, double hi) {
                        const JVal* x = f.get(k);
                        if (x && x->t == JVal::Num) { F.has |= bit; *v = float(std::max(lo, std::min(hi, x->n))); }
                    };
                    num("opacity", kFOpacity, &F.opacity, 0, 1);
                    num("bright", kFBright, &F.bright, 0, 1);
                    num("scale", kFScale, &F.scale, 0.01, 20);
                    num("streak", kFStreak, &F.streak, 0, 1);
                    num("dx", kFDx, &F.dx, -5000, 5000);
                    num("dy", kFDy, &F.dy, -5000, 5000);
                    num("amount", kFAmount, &F.amount, F.kind == 10 ? 0.2 : 0, F.kind == 4 ? 200 : F.kind == 10 ? 2 : 1);
                    num("intensity", kFIntensity, &F.intensity, 0, 10);
                    num("radius", kFRadius, &F.radius, 1, 20000);
                    num("angle", kFAngle, &F.angle, -720, 720);
                    num("height", kFHeight, &F.height, 5, 89);
                    num("dark", kFDark, &F.dark, 0, 3);
                    num("flicker", kFFlicker, &F.flicker, 0, 1);
                    num(F.kind == 9 ? "red" : "glow", kFGlow, &F.glow, 0, 1);
                    const std::string c = f.str(F.kind == 0 ? "tint" : "color", "");
                    if (c.size() == 7 && c[0] == '#') { F.has |= kFColor; F.color = HexColor(c, 0xFFFFFF); }
                    F.play = f.flag("play", false); F.front = f.flag("front", false); F.add = f.flag("add", false);
                    F.playFrames = f.flag("playFrames", false);
            F.anim = f.str("anim", "");
                    if (const JVal* so = f.get("solid"); so && so->t == JVal::Bool) F.solid = so->b ? 1 : 0;
                    if (F.kind == 8) {
                        F.file = f.str("file", "");
                        F.volume = float(std::max(0.0, std::min(2.0, f.num("volume", 1))));
                        F.pan = float(std::max(-1.0, std::min(1.0, f.num("pan", 0))));
                        F.loop = f.flag("loop", false);
                    }
                    F.delay = float(std::max(0.0, std::min(600.0, f.num("delay", 0)))) * 1000.f;
                    F.in = float(std::max(0.0, std::min(600.0, f.num("in", 0.5)))) * 1000.f;
                    const double hold = f.num("hold", -1);
                    F.hold = hold < 0 ? -1.f : float(std::min(3600.0, hold)) * 1000.f;
                    F.out = float(std::max(0.0, std::min(600.0, f.num("out", 0.5)))) * 1000.f;
                    T.fx.push_back(F);
                }
            d->triggers.push_back(T);
        }
    const auto hasBoxes = [](const JVal& l) { const JVal* co = l.t == JVal::Obj ? l.get("colliders") : nullptr; return co && co->t == JVal::Arr && !co->a.empty(); };
    bool boxStage = false;   // any layer with collision boxes
    if (const JVal* ls = j.get("layers"); ls && ls->t == JVal::Arr) for (const JVal& l : ls->a) boxStage = boxStage || hasBoxes(l);
    if (const JVal* ls = j.get("layers"); ls && ls->t == JVal::Arr)
        for (const JVal& l : ls->a) {
            if (l.t != JVal::Obj) continue;
            LayerDef L;
            L.name = l.str("name", "");
            L.image = l.str("image", "");
            L.depth = float(std::max(-100.0, std::min(10.0, l.num("depth", -1))));   // (-30 until 2026-12-06; the base game draws as far as z -100 000)
            // Depth 0 = -1, but a layer with collision boxes may stand right at the fighters (drawn where its boxes are, 2026-12-26), and
            // so may every model of a stage with boxes: Tidebreak's rock is three models, only the middle one has the boxes, and its
            // neighbours stood a step further back, so the rock was split open (the floors' glow models of other stages too).
            if (L.depth == 0.f && !hasBoxes(l) && !(boxStage && !l.str("model", "").empty())) L.depth = -1.f;
            L.x = float(l.num("x", 0)); L.y = float(l.num("y", 0));
            L.scale = float(std::max(0.05, std::min(20.0, l.num("scale", 1))));
            L.opacity = float(std::max(0.0, std::min(1.0, l.num("opacity", 1))));
            L.repeat = l.flag("repeat", true); L.visible = l.flag("visible", true); L.shadows = l.flag("shadows", false);
            if (l.str("shadows", "") == "wall") L.shadows = true;
            if (l.str("shadows", "") == "floor") L.shadows = L.shadowFloor = true;
            L.shadowFoot = l.str("shadowFoot", "") == "auto" ? -2.f : float(std::max(-1.0, std::min(16384.0, l.num("shadowFoot", -1))));
            L.sx = float(std::max(0.02, std::min(20.0, std::fabs(l.num("sx", 1))))); L.sy = float(std::max(0.02, std::min(20.0, std::fabs(l.num("sy", 1)))));
            L.flipX = l.num("sx", 1) < 0; L.flipY = l.num("sy", 1) < 0;
            L.overFloor = l.flag("overFloor", false);
            L.isFloor = l.flag("floor", false);   // (TheSplitScreenGuy 2026-12-09: a picture of the ground, e.g. a converted stage's grass)
            L.floorCut = L.overFloor && l.flag("floorCut", false);
            L.underFloor = !L.overFloor && !L.isFloor && l.flag("underFloor", false);
            L.noHaze = l.flag("noHaze", false);
            L.behind = l.flag("behind", false);
            L.fxLight = l.flag("fxLight", false);
            L.normals = l.flag("normals", false);
            L.normalStr = float(std::max(0.0, std::min(3.0, l.num("normalStr", 1))));
            L.normalLights = int(std::max(0.0, std::min(8.0, l.num("normalLights", 0))));
            L.once = l.flag("once", false);
            L.noShake = l.flag("noShake", false); L.atLanding = l.flag("atLanding", false);
            L.dropRate = float(std::max(-4.0, std::min(4.0, l.num("dropRate", 1))));
            L.platform = l.flag("platform", false);
            L.platAlways = j.flag("platformsAlways", false);
            L.platformTop = float(std::max(0.0, l.num("platformTop", 0)));
            L.platformOff = l.flag("platformOff", false);
        L.sticky = l.flag("stickyEdges", false); L.boxesMove = l.flag("boxesMove", false); L.noDrop = l.flag("noDrop", false);
            if (const JVal* co = l.get("colliders"); co && co->t == JVal::Arr)
                for (const JVal& c : co->a) {
                    if (c.t != JVal::Arr || c.a.size() < 4 || L.solids.size() >= size_t(kMaxSolids)) continue;
                    float v[4]; for (int q = 0; q < 4; q++) v[q] = c.a[size_t(q)].t == JVal::Num ? float(std::max(-1e5, std::min(1e5, c.a[size_t(q)].n))) : 0.f;
                    if (v[2] > 0.f && v[3] > 0.f) L.solids.push_back({v[0], v[1], v[2], v[3], c.a.size() > 4 && c.a[4].t == JVal::Num ? float(c.a[4].n) : 0.f, c.a.size() > 5 && c.a[5].t == JVal::Num ? int(c.a[5].n) : 0});   // (6th value 1 = a kill box, 2 = a hurt box with its damage and knockback after it, 2026-12-26)
                    if (v[2] > 0.f && v[3] > 0.f && L.solids.back().kind == 2) {
                        if (c.a.size() > 6 && c.a[6].t == JVal::Num) L.solids.back().dmg = float(std::max(1.0, std::min(100.0, c.a[6].n)));
                        if (c.a.size() > 7 && c.a[7].t == JVal::Num) L.solids.back().push = float(std::max(1.0, std::min(4.0, c.a[7].n)));
                        if (c.a.size() > 8 && c.a[8].t == JVal::Num) L.solids.back().lift = float(std::max(0.0, std::min(1200.0, c.a[8].n)));   // (how high it throws them, 2026-12-27)
                    }
                }
            L.additive = l.flag("additive", false);
            L.frames = std::max(1, std::min(256, int(l.num("frames", 1))));
            L.cols = std::max(1, std::min(L.frames, int(l.num("cols", L.frames))));
            if (const JVal* m = l.get("ms"); m && m->t == JVal::Arr)
                for (const JVal& v : m->a) if (v.t == JVal::Num && L.ms.size() < 4096) L.ms.push_back(std::max(10, std::min(60000, int(v.n))));
            // "order" (2026-12-12, COTA Danger Room's fish): the cell each frame shows, so a long replay keeps each pose
            // once in the sheet; "cells" = how many cells the sheet holds (its grid: cells / cols rows). Frames =
            // order's length (<= 4096), each with its ms. Pictures only (a model's sheet ignores it).
            if (const JVal* o = l.get("order"); o && o->t == JVal::Arr && !o->a.empty()) {
                L.cells = std::max(1, std::min(1024, int(l.num("cells", L.frames))));
                for (const JVal& v : o->a) if (L.order.size() < 4096) L.order.push_back(uint16_t(v.t == JVal::Num ? std::max(0, std::min(L.cells - 1, int(v.n))) : 0));
                L.frames = int(L.order.size());
                L.cols = std::max(1, std::min(L.cells, int(l.num("cols", L.cells))));
                // "boxes" (2026-12-12: the Danger Room's fish sat in manta-sized cells, 90 % empty): with "order", each
                // cell cropped tight and packed anywhere in the sheet - [x, y, w, h, ox, oy] per cell = its rectangle in
                // the sheet and its top-left corner inside the frame ("frameW" x "frameH", the size the layer is placed
                // and scaled as). A cell with w or h 0 draws nothing. Needs one box per cell, else the grid is used.
                const JVal* b = l.get("boxes");
                const int fw = int(l.num("frameW", 0)), fh = int(l.num("frameH", 0));
                if (b && b->t == JVal::Arr && int(b->a.size()) == L.cells && fw > 0 && fh > 0 && fw <= 8192 && fh <= 8192) {
                    for (const JVal& e : b->a) {
                        uint16_t q[6] = {};
                        if (e.t == JVal::Arr) for (size_t k = 0; k < 6 && k < e.a.size(); k++)
                            q[k] = uint16_t(e.a[k].t == JVal::Num ? std::max(0, std::min(16384, int(e.a[k].n))) : 0);
                        L.boxes.push_back({q[0], q[1], q[2], q[3], q[4], q[5]});
                    }
                    L.boxW = fw; L.boxH = fh;
                }
            }
            L.video = l.str("video", "");
            if (!L.video.empty()) {                // (a film is one picture: no frame sheet, no relief)
                L.videoOpt.loop = l.flag("videoLoop", true);
                L.videoOpt.speed = float(std::max(0.05, std::min(4.0, l.num("videoSpeed", 1))));
                L.videoOpt.start = float(std::max(0.0, std::min(36000.0, l.num("videoStart", 0))));
                L.videoOpt.loopFrom = float(std::max(0.0, std::min(36000.0, l.num("videoLoopFrom", 0))));
                L.videoOpt.loopTo = float(std::max(0.0, std::min(36000.0, l.num("videoLoopTo", 0))));
                L.frames = L.cols = 1; L.ms.clear(); L.order.clear(); L.cells = 0; L.boxes.clear(); L.normals = false;
            }
            L.scrollX = float(std::max(-5000.0, std::min(5000.0, l.num("scrollX", 0))));
            L.scrollY = float(std::max(-5000.0, std::min(5000.0, l.num("scrollY", 0))));
            L.repShiftX = float(std::max(-100000.0, std::min(100000.0, l.num("repeatShiftX", 0))));
            L.repShiftY = float(std::max(-100000.0, std::min(100000.0, l.num("repeatShiftY", 0))));
            L.repeatY = l.flag("repeatY", false);
            L.gapX = float(std::max(0.0, std::min(20000.0, l.num("gapX", 0))));
            L.bob =float(std::max(-2000.0, std::min(2000.0, l.num("bob", 0))));
            L.bobT = float(std::max(0.1, std::min(600.0, l.num("bobT", 4))));
            L.bobFrom = float(std::max(0.0, std::min(36000.0, l.num("bobFrom", 0))));
            L.bobPhase = float(l.num("bobPhase", 0));
            L.angle = float(std::fmod(l.num("angle", 0), 360.0));
            L.spin = float(std::max(-3600.0, std::min(3600.0, l.num("spin", 0))));
            L.tint = HexColor(l.str("tint", "#ffffff"), 0xFFFFFF);
            L.bright = float(std::max(0.0, std::min(1.0, l.num("bright", 1))));
            L.extrude = float(std::max(0.0, std::min(200.0, l.num("extrude", 0))));
            L.extrudeShade = float(std::max(0.0, std::min(1.0, l.num("extrudeShade", 0.55))));
            L.extrudeSmooth = l.flag("extrudeSmooth", false);
            L.tilt = float(std::max(-90.0, std::min(90.0, l.num("tilt", 0))));
            L.model = l.str("model", "");
            if (!L.model.empty()) {
                // (worldPose layers - decoded moving scenery - sit tens of thousands of units out: not clamped)
                L.z = l.flag("worldPose", false) ? float(l.num("z", 0)) : float(std::max(-30000.0, std::min(30000.0, l.num("z", 0))));
                L.yaw = float(l.num("yaw", 0)); L.pitch = float(l.num("pitch", 0)); L.roll = float(l.num("roll", 0));
                L.spinX = float(std::max(-3600.0, std::min(3600.0, l.num("spinX", 0))));
                L.spinZ = float(std::max(-3600.0, std::min(3600.0, l.num("spinZ", 0))));
                L.light = float(std::max(0.0, std::min(1.0, l.num("light", 0.5))));
                L.twoSided = l.flag("twoSided", false); L.depthTest = l.flag("depthTest", true);
                L.scale = float(std::max(0.001, std::min(1000.0, l.num("scale", 1))));
                L.scaleX = float(std::max(0.001, std::min(1000.0, l.num("scaleX", 1))));
                L.scaleY = float(std::max(0.001, std::min(1000.0, l.num("scaleY", 1))));
                L.scaleZ = float(std::max(0.001, std::min(1000.0, l.num("scaleZ", 1))));
                L.normalMap = l.str("normalMap", ""); L.heightMap = l.str("heightMap", "");
                L.bump = float(std::max(0.0, std::min(20.0, l.num("bump", 1))));
                L.id = l.str("id", ""); L.parent = l.str("parent", "");
                L.loop = float(std::max(0.0, std::min(3600.0, l.num("loop", 0))));
                { const std::string ck = l.str("clock", ""); L.clock = ck == "minute" ? 1 : ck == "hour" ? 2 : 0; }
                L.worldPose = l.flag("worldPose", false);
                L.poseBlend = l.flag("poseBlend", false);
                L.wave = float(std::max(-2000.0, std::min(2000.0, l.num("wave", 0))));
                L.waveT = float(std::max(0.05, std::min(600.0, l.num("waveT", 6))));
                L.waveStep = float(std::max(-360.0, std::min(360.0, l.num("waveStep", 30))));
                L.uvScrollU = float(std::max(-100.0, std::min(100.0, l.num("uvScrollU", 0))));
                L.uvScrollV = float(std::max(-100.0, std::min(100.0, l.num("uvScrollV", 0))));
                if (const JVal* ps = l.get("poses"); ps && ps->t == JVal::Arr)
                    for (const JVal& q : ps->a) if (q.t == JVal::Str && L.poses.size() < 63) L.poses.push_back(q.s);
                if (const JVal* pm = l.get("poseMs"); pm && pm->t == JVal::Arr) {
                    for (const JVal& q : pm->a) if (q.t == JVal::Num && L.poseMs.size() < 64) L.poseMs.push_back(int(std::max(1.0, std::min(60000.0, q.n))));
                } else if (pm && pm->t == JVal::Num) L.poseMs.push_back(int(std::max(1.0, std::min(60000.0, pm->n))));
                L.pulse = float(std::max(0.0, std::min(1.0, l.num("pulse", 0))));
                L.pulseT = float(std::max(0.05, std::min(600.0, l.num("pulseT", 1))));
                L.pulsePhase = float(std::max(0.0, std::min(1.0, l.num("pulsePhase", 0))));
                L.pulsePow = float(std::max(1.0, std::min(200.0, l.num("pulsePow", 1))));
                L.zoomGrow = float(std::max(0.0, std::min(5.0, l.num("zoomGrow", 0))));
                L.zoomGrowX = float(l.num("zoomGrowX", 0)); L.zoomGrowY = float(l.num("zoomGrowY", 0)); L.zoomGrowAtZ = float(l.num("zoomGrowAtZ", 0));
                L.zoomGrowZ = l.flag("zoomGrowZ", false);
                L.zoomGrowWide = float(std::max(0.1, std::min(10.0, l.num("zoomGrowWide", 1))));
                if (const std::string zd = l.str("zoomDark", ""); !zd.empty()) L.zoomDark = int(HexColor(zd, 0));
                L.zoomDarkFrom = float(l.num("zoomDarkFrom", 0)); L.zoomDarkTo = float(l.num("zoomDarkTo", 0));
            }
            // keyframes ("keys" + "loop"): models (above), and since 2026-12-09 pictures too - x / y / scale only (the
            // converted COTA shrine's tray carrier walks across and back; its frame sheet loops over the same "loop")
            if (L.model.empty()) L.loop = float(std::max(0.0, std::min(3600.0, l.num("loop", 0))));
            auto readKeys = [&L](const JVal* ks, std::vector<MKey>& out) {
                if (!ks || ks->t != JVal::Arr) return;
                for (const JVal& k : ks->a) {
                    if (k.t != JVal::Obj || out.size() >= 8192) continue;   // (8192: recorded movers keyed at every change, 2026-12-12; 2048 2026-12-10; was 256)
                    MKey q;
                    q.t = float(std::max(0.0, std::min(3600.0, k.num("t", 0))));
                    q.x = float(k.num("x", L.x)); q.y = float(k.num("y", L.y)); q.z = float(k.num("z", L.z));
                    q.yaw = float(k.num("yaw", L.yaw)); q.pitch = float(k.num("pitch", L.pitch)); q.roll = float(k.num("roll", L.roll));
                    q.scale = float(std::max(0.001, std::min(1000.0, k.num("scale", L.scale))));
                    // the picture slid across the model at this key, in repeats: a globe that turns faster and faster (TheSplitScreenGuy 2026-12-30, Silo)
                    q.u = float(k.num("slideU", 0)); q.v = float(k.num("slideV", 0));
                    if (q.u != 0.f || q.v != 0.f) L.keySlide = true;
                    const std::string e = k.str("ease", "smooth");
                    q.ease = e == "linear" ? 1 : e == "hold" ? 2 : 0;
                    out.push_back(q);
                }
                std::stable_sort(out.begin(), out.end(), [](const MKey& a, const MKey& b) { return a.t < b.t; });
            };
            readKeys(l.get("keys"), L.keys);
            if (const JVal* as = l.get("anims"); as && as->t == JVal::Arr)
                for (const JVal& a : as->a) {
                    if (a.t != JVal::Obj || L.anims.size() >= 32) continue;
                    AnimDef A;
                    A.name = a.str("name", "");
                    readKeys(a.get("keys"), A.keys);
                    A.loop = float(std::max(0.0, std::min(3600.0, a.num("loop", 0))));
                    A.once = a.flag("once", false);
                    if (!A.name.empty()) L.anims.push_back(std::move(A));
                }
            d->layers.push_back(L);
            // (images share atlas textures: no longer one texture slot each). Was 64: Neon Harbor (70 layers) silently
            // lost its last 6 - the floor rain and every front layer (2026-12-06). Logged now when a stage goes over.
            if (d->layers.size() >= 256) { Logf("customstage: only the first 256 layers are used"); break; }
        }
    return true;
}

// ---- image decoding (WIC, on the loader thread) -------------------------------------------------------------
uint32_t Pow2(uint32_t v) { uint32_t p = 8; while (p < v && p < kMaxPic) p <<= 1; return p; }
// img padded to powers of two. kx / ky: how much a picture over kMaxPic was scaled down (1 = not): it is still placed at its
// file's size, as the editor draws it (2026-12-23: Ringworld's 6144-wide paving came out a third too small and too low)
struct Picture { gfx::Image img; uint32_t w = 0, h = 0; bool ok = false; float kx = 1.f, ky = 1.f; };
bool Decode(IWICImagingFactory* f, const std::wstring& path, Picture* out) {
    IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICFormatConverter* cv = nullptr;
    IWICBitmapScaler* sc = nullptr;
    bool ok = false;
    if (SUCCEEDED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(f->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
        UINT w = 0, h = 0;
        cv->GetSize(&w, &h);
        IWICBitmapSource* src = cv;
        if (w > kMaxPic || h > kMaxPic) {   // too big for one texture: scaled down to fit
            // (2026-12-13, COTA shrine's 4608-wide fire came out BLUE: the Fant scaler works in its own 32bpp BGRA, so
            // scaling after the RGBA conversion swapped red / blue - as the thumbnails once did. Scale the decoded
            // frame first, then convert the scaled result to RGBA.)
            double k = std::min(double(kMaxPic) / w, double(kMaxPic) / h);
            UINT nw = std::max(1u, UINT(w * k)), nh = std::max(1u, UINT(h * k));
            IWICFormatConverter* cv2 = nullptr;
            if (SUCCEEDED(f->CreateBitmapScaler(&sc)) && SUCCEEDED(sc->Initialize(fr, nw, nh, WICBitmapInterpolationModeFant)) &&
                SUCCEEDED(f->CreateFormatConverter(&cv2)) &&
                SUCCEEDED(cv2->Initialize(sc, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
                cv->Release(); cv = cv2; src = cv; out->kx = float(nw) / w; out->ky = float(nh) / h; w = nw; h = nh;
            } else if (cv2) cv2->Release();
        }
        if (w && h && w <= kMaxPic && h <= kMaxPic) {
            std::vector<uint32_t> px(size_t(w) * h);
            if (SUCCEEDED(src->CopyPixels(nullptr, w * 4, UINT(px.size() * 4), reinterpret_cast<BYTE*>(px.data())))) {
                out->w = w; out->h = h;
                out->img.width = Pow2(w); out->img.height = Pow2(h);
                out->img.px.assign(size_t(out->img.width) * out->img.height, 0);
                for (UINT y = 0; y < h; y++) memcpy(&out->img.px[size_t(y) * out->img.width], &px[size_t(y) * w], w * 4);
                ok = out->ok = true;
            }
        }
    }
    if (sc) sc->Release();
    if (cv) cv->Release();
    if (fr) fr->Release();
    if (dec) dec->Release();
    return ok;
}

// A "wall" layer's shadow seam (layer "shadowFoot", TheSplitScreenGuy 2026-12-13: "check what layer is rendered the highest... the
// floor is the highest, until it gets to the wall, then the wall is"): foot > 0 = a fixed picture row (everything above
// it is the wall, the painted floor below it takes the floor's shadow); -2 = "auto": the picture's solid pixels (alpha
// >= 128) as rectangles, each column's seam = its lowest solid row. Runs of solid rows per column, joined sideways while
// a neighbour column has the same run and the same seam (a picture with too many: columns taken 2, 4, 8 at a time).
// Sheets / tight cells: auto is not offered (no mask = no seam).
std::shared_ptr<const WallMask> BuildWallMask(const Picture& pic, const LayerDef& ld, float foot) {
    auto m = std::make_shared<WallMask>();
    if (foot > 0.f) {
        const int16_t r0 = int16_t(std::lround(std::min(30000.f, foot)));
        m->w = 1; m->h = 32767;
        m->rects.push_back({0, 1, r0, 32767, r0});
        m->seams.push_back({0, 1, r0});
        return m;
    }
    if (foot != -2.f || !pic.ok || ld.frames > 1 || ld.cols > 1 || !ld.boxes.empty() || pic.w > 30000 || pic.h > 30000) return nullptr;
    const int w = int(pic.w), h = int(pic.h), stride = int(pic.img.width);
    m->w = w; m->h = h;
    std::vector<uint8_t> solRow(static_cast<size_t>(h));
    std::vector<std::pair<int, int>> runs;
    std::vector<WallRect> open, next;
    std::vector<char> used;
    for (int f = 1; f <= 8; f *= 2) {
        m->rects.clear(); m->seams.clear(); open.clear();
        const int cols = (w + f - 1) / f;
        for (int c = 0; c <= cols; c++) {
            runs.clear();
            int seam = -1;
            const int16_t c0 = int16_t(std::min(w, c * f)), c1 = int16_t(std::min(w, (c + 1) * f));
            if (c < cols) {
                for (int r = 0; r < h; r++) {   // r counted from the bottom
                    const uint32_t* row = &pic.img.px[size_t(h - 1 - r) * stride];
                    uint8_t s = 0;
                    for (int x = c0; x < c1 && !s; x++) s = (row[x] >> 24) >= 128;
                    solRow[size_t(r)] = s;
                }
                for (int r = 0; r < h;) {
                    while (r < h && !solRow[size_t(r)]) r++;
                    if (r >= h) break;
                    const int s = r;
                    while (r < h && solRow[size_t(r)]) r++;
                    runs.push_back({s, r});
                }
                seam = runs.empty() ? -1 : runs[0].first;
                if (!m->seams.empty() && m->seams.back().sr == seam && m->seams.back().c1 == c0) m->seams.back().c1 = c1;
                else m->seams.push_back({c0, c1, int16_t(seam)});
            }
            used.assign(runs.size(), 0);
            next.clear();
            for (WallRect o : open) {
                size_t j = 0;
                while (j < runs.size() && !(!used[j] && runs[j].first == o.r0 && runs[j].second == o.r1 && seam == o.sr)) j++;
                if (j < runs.size()) { used[j] = 1; o.c1 = c1; next.push_back(o); }
                else m->rects.push_back(o);
            }
            for (size_t j = 0; j < runs.size(); j++)
                if (!used[j]) next.push_back({c0, c1, int16_t(runs[j].first), int16_t(runs[j].second), int16_t(seam)});
            open.swap(next);
        }
        if (m->rects.size() <= 1500) break;
    }
    Logf("customstage: \"%s\": shadow wall %d x %d, %d solid rectangles, %d seam steps", ld.name.c_str(), w, h,
         int(m->rects.size()), int(m->seams.size()));
    return m;
}

// ---- 3D models (TheSplitScreenGuy 2026-12-06) -------------------------------------------------------------------------------
// A triangle soup in the OBJ's own winding (counter-clockwise from outside); u / v in the picture (v down).
// vi = its OBJ "v" number (0-based: corners sharing it move together under "wave"); ru / rv = its uv as the file
// gives it (u / v are moved into the atlas page at load; the tiling path folds ru / rv itself)
// fr = which shape ("poses": 0 = "model" itself)
struct MeshVtx { float x, y, z, nx, ny, nz, u, v; uint32_t rgb; int vi; float ru, rv; int fr; };
// nvi = its OBJ vertices (EmitModel's per-vertex cache; 0 = not counted); boxes = the bounds of every kBoxTris triangles
struct MeshBox { float lo[3], hi[3]; };
constexpr size_t kBoxTris = 32;
struct Mesh { std::vector<MeshVtx> v; float rad = 0; int poses = 1; int nvi = 0; bool blendVi = false; std::vector<MeshBox> boxes; };
// Corners at exactly the same place get the same vi (2026-12-25: Titan 3D cost 8 ms a frame on the Deck - its OBJs give
// every triangle its own points, 101 000 for 22 000 places, so EmitModel's per-vertex cache never hit). Before IndexMesh;
// not for a "wave" model: its bob runs on the OBJ's own numbers. blended = its shapes are blended ("poseBlend"): corners
// share a vi only when they are at the same place in every shape, and the cache then works for blended shapes too
// (blendVi; Rampage Row's monster).
void WeldMesh(Mesh* m, bool blended) {
    const size_t nv = m->v.size(), np = blended && m->poses > 1 ? size_t(m->poses) : 1;
    if (!nv || nv % np) return;
    const size_t per = nv / np;
    for (size_t i = 0; np > 1 && i < nv; i++) if (m->v[i].fr != int(i / per)) return;   // (shapes of different sizes)
    size_t cap = 16;
    while (cap < per * 2) cap *= 2;
    std::vector<int> slot(cap, -1);   // -> the first corner at that place
    auto same = [&](size_t a, size_t b) {
        for (size_t k = 0; k < np; k++) if (memcmp(&m->v[a + k * per].x, &m->v[b + k * per].x, 12) != 0) return false;   // x, y, z: the exact bits
        return true;
    };
    int next = 0;
    for (size_t i = 0; i < per; i++) {
        uint32_t b[3];
        memcpy(b, &m->v[i].x, 12);
        uint32_t h = b[0] * 0x9E3779B1u ^ b[1] * 0x85EBCA77u ^ b[2] * 0xC2B2AE3Du;
        h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 13;
        size_t s = h & (cap - 1);
        while (slot[s] >= 0 && !same(size_t(slot[s]), i)) s = (s + 1) & (cap - 1);
        int vi;
        if (slot[s] < 0) { slot[s] = int(i); vi = next++; } else vi = m->v[size_t(slot[s])].vi;
        for (size_t k = 0; k < np; k++) m->v[i + k * per].vi = vi;
    }
    m->blendVi = np > 1;
}
void IndexMesh(Mesh* m) {
    m->nvi = 0;
    for (const MeshVtx& v : m->v) m->nvi = std::max(m->nvi, v.vi + 1);
    m->boxes.clear();
    const size_t per = kBoxTris * 3;
    for (size_t at = 0; at < m->v.size(); at += per) {
        MeshBox b{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        for (size_t i = at; i < std::min(m->v.size(), at + per); i++) {
            const float p[3] = {m->v[i].x, m->v[i].y, m->v[i].z};
            for (int q = 0; q < 3; q++) { b.lo[q] = std::min(b.lo[q], p[q]); b.hi[q] = std::max(b.hi[q], p[q]); }
        }
        m->boxes.push_back(b);
    }
}
constexpr size_t kMaxModelTris = 60000;   // per model file
bool ValidModel(const std::string& s) {
    if (s.size() < 5 || s.size() > 64 || s[0] == '.' || s.find("..") != std::string::npos) return false;
    for (char c : s) if (!(isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.')) return false;
    std::string ext = s.substr(s.size() - 4);
    for (auto& c : ext) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return ext == ".obj";
}
// OBJ: v x y z [r g b], vt u v, vn x y z, f a[/t][/n] ... (polygons fanned, negative indices); the rest ignored.
bool ParseObj(const std::string& text, Mesh* m) {
    std::vector<float> P, C, T, N;   // P / C: 3 per v, T: 2 per vt, N: 3 per vn
    const char* p = text.data(); const char* e = p + text.size();
    auto num = [&](const char*& q, float* out) {
        while (q < e && (*q == ' ' || *q == '\t')) q++;
        char* end = nullptr;
        const double v = strtod(q, &end);
        if (end == q) return false;
        *out = float(v); q = end; return true;
    };
    while (p < e) {
        const char* le = static_cast<const char*>(memchr(p, '\n', size_t(e - p)));
        if (!le) le = e;
        std::string line(p, le);
        p = le + 1;
        const char* q = line.c_str();
        while (*q == ' ' || *q == '\t') q++;
        if (q[0] == 'v' && (q[1] == ' ' || q[1] == '\t')) {
            q += 2; float a[6] = {0, 0, 0, 1, 1, 1}; int k = 0;
            const char* qq = q; const char* qe = line.c_str() + line.size(); (void)qe;
            for (; k < 6; k++) { float v; const char* save = qq; if (!num(qq, &v)) { qq = save; break; } a[k] = v; }
            if (k < 3) return false;
            P.insert(P.end(), a, a + 3); C.insert(C.end(), a + 3, a + 6);
        } else if (q[0] == 'v' && q[1] == 't') {
            q += 2; float a[2] = {0, 0}; num(q, &a[0]); num(q, &a[1]); T.insert(T.end(), a, a + 2);
        } else if (q[0] == 'v' && q[1] == 'n') {
            q += 2; float a[3] = {0, 0, 1}; num(q, &a[0]); num(q, &a[1]); num(q, &a[2]); N.insert(N.end(), a, a + 3);
        } else if (q[0] == 'f' && (q[1] == ' ' || q[1] == '\t')) {
            q += 2;
            int idx[64][3]; int nc = 0;
            while (*q && nc < 64) {
                while (*q == ' ' || *q == '\t' || *q == '\r') q++;
                if (!*q) break;
                int r[3] = {0, 0, 0};
                for (int s = 0; s < 3; s++) {
                    char* end = nullptr;
                    const long v = strtol(q, &end, 10);
                    if (end != q) { r[s] = int(v); q = end; }
                    if (*q == '/') q++; else break;
                }
                while (*q && *q != ' ' && *q != '\t' && *q != '\r') q++;
                const int counts[3] = {int(P.size() / 3), int(T.size() / 2), int(N.size() / 3)};
                for (int s = 0; s < 3; s++) {
                    if (r[s] < 0) r[s] = counts[s] + r[s]; else r[s] = r[s] - 1;   // 0-based, -1 = none
                    if (r[s] < 0 || r[s] >= counts[s]) r[s] = -1;
                }
                if (r[0] < 0) return false;
                idx[nc][0] = r[0]; idx[nc][1] = r[1]; idx[nc][2] = r[2]; nc++;
            }
            for (int t = 1; t + 1 < nc && m->v.size() / 3 < kMaxModelTris; t++) {
                const int tri[3] = {0, t, t + 1};
                const float* A = &P[size_t(idx[0][0]) * 3]; const float* B = &P[size_t(idx[t][0]) * 3]; const float* Cc = &P[size_t(idx[t + 1][0]) * 3];
                float fn[3] = {(B[1] - A[1]) * (Cc[2] - A[2]) - (B[2] - A[2]) * (Cc[1] - A[1]), (B[2] - A[2]) * (Cc[0] - A[0]) - (B[0] - A[0]) * (Cc[2] - A[2]),
                               (B[0] - A[0]) * (Cc[1] - A[1]) - (B[1] - A[1]) * (Cc[0] - A[0])};
                const float fl = std::sqrt(fn[0] * fn[0] + fn[1] * fn[1] + fn[2] * fn[2]);
                if (fl > 1e-12f) { fn[0] /= fl; fn[1] /= fl; fn[2] /= fl; } else { fn[0] = 0; fn[1] = 0; fn[2] = 1; }
                for (int c : tri) {
                    MeshVtx v{};
                    const int* r = idx[c];
                    v.x = P[size_t(r[0]) * 3]; v.y = P[size_t(r[0]) * 3 + 1]; v.z = P[size_t(r[0]) * 3 + 2]; v.vi = r[0];
                    auto ch = [&](int k) { return uint32_t(std::lround(std::max(0.f, std::min(1.f, C[size_t(r[0]) * 3 + k])) * 255.f)); };
                    v.rgb = ch(0) << 16 | ch(1) << 8 | ch(2);
                    if (r[1] >= 0) { v.u = T[size_t(r[1]) * 2]; v.v = 1.f - T[size_t(r[1]) * 2 + 1]; } else { v.u = 0.5f; v.v = 0.5f; }
                    if (r[2] >= 0) { v.nx = N[size_t(r[2]) * 3]; v.ny = N[size_t(r[2]) * 3 + 1]; v.nz = N[size_t(r[2]) * 3 + 2]; }
                    else { v.nx = fn[0]; v.ny = fn[1]; v.nz = fn[2]; }
                    m->rad = std::max(m->rad, std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z));
                    m->v.push_back(v);
                }
            }
        }
    }
    return !m->v.empty();
}
// A model's rotation (degrees): yaw around y, then pitch around x, then roll around z -> row-major 3 x 3.
void RotMat(double yaw, double pitch, double roll, float R[9]) {
    const double d = 0.017453292519943295, cy = std::cos(yaw * d), sy = std::sin(yaw * d), cp = std::cos(pitch * d), sp = std::sin(pitch * d),
                 cr = std::cos(roll * d), sr = std::sin(roll * d);
    // R = Ry * Rx * Rz
    const double Rz[9] = {cr, -sr, 0, sr, cr, 0, 0, 0, 1}, Rx[9] = {1, 0, 0, 0, cp, -sp, 0, sp, cp}, Ry[9] = {cy, 0, sy, 0, 1, 0, -sy, 0, cy};
    double T[9], O[9];
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) { T[i * 3 + j] = 0; for (int k = 0; k < 3; k++) T[i * 3 + j] += Rx[i * 3 + k] * Rz[k * 3 + j]; }
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) { O[i * 3 + j] = 0; for (int k = 0; k < 3; k++) O[i * 3 + j] += Ry[i * 3 + k] * T[k * 3 + j]; }
    for (int i = 0; i < 9; i++) R[i] = float(O[i]);
}
// The stage's lights as a model sees them: key directions (towards the light, world: y up, z to the camera) and the
// ambient colour (default a mid grey when the stage has none).
struct KeyDir { float x, y, z, r, g, b; };
void KeyLights(const std::vector<stagelight::Light>& ls, std::vector<KeyDir>* keys, float amb[3]) {
    keys->clear();
    bool haveAmb = false;
    amb[0] = amb[1] = amb[2] = 0.f;
    for (const stagelight::Light& l : ls) {
        if (l.off) continue;
        if (l.type == stagelight::kKey) {
            const float x = l.x, y = -l.y, z = l.depth, len = std::sqrt(x * x + y * y + z * z);
            if (len > 1e-4f) keys->push_back({x / len, y / len, z / len, l.r * l.intensity, l.g * l.intensity, l.b * l.intensity});
        } else if (l.type == stagelight::kAmbient) {
            haveAmb = true; amb[0] += l.r * l.intensity; amb[1] += l.g * l.intensity; amb[2] += l.b * l.intensity;
        }
    }
    if (!haveAmb) amb[0] = amb[1] = amb[2] = 0.45f;
    if (keys->empty()) keys->push_back({-0.4f, 0.7f, 0.6f, 0.7f, 0.7f, 0.7f});
}
// Normal / height map: the key + ambient light per texel, multiplied into the albedo picture (in place). Normals in
// tangent space (from each triangle's uv layout), turned by the model's yaw / pitch / roll.
void BakeNormals(const Mesh& m, const Picture* nrm, const Picture* hgt, float bump, const float R[9], const std::vector<stagelight::Light>& ls, Picture* albedo) {
    if (!albedo->ok || (!nrm && !hgt)) return;
    std::vector<KeyDir> keys; float amb[3];
    KeyLights(ls, &keys, amb);
    const int W = int(albedo->w), H = int(albedo->h), PW = int(albedo->img.width);
    auto sampleN = [&](float u, float v, float out[3]) {   // tangent-space normal at uv
        if (nrm && nrm->ok) {
            const int x = std::max(0, std::min(int(nrm->w) - 1, int(u * nrm->w))), y = std::max(0, std::min(int(nrm->h) - 1, int(v * nrm->h)));
            const uint32_t c = nrm->img.px[size_t(y) * nrm->img.width + x];
            out[0] = float(c & 255) / 127.5f - 1.f; out[1] = float((c >> 8) & 255) / 127.5f - 1.f; out[2] = float((c >> 16) & 255) / 127.5f - 1.f;
        } else {
            auto h = [&](int x, int y) {
                x = std::max(0, std::min(int(hgt->w) - 1, x)); y = std::max(0, std::min(int(hgt->h) - 1, y));
                const uint32_t c = hgt->img.px[size_t(y) * hgt->img.width + x];
                return (float(c & 255) + float((c >> 8) & 255) + float((c >> 16) & 255)) / 765.f;
            };
            const int x = int(u * hgt->w), y = int(v * hgt->h);
            out[0] = -(h(x + 1, y) - h(x - 1, y)) * 4.f * bump; out[1] = (h(x, y + 1) - h(x, y - 1)) * 4.f * bump; out[2] = 1.f;   // (v down: +y up)
        }
        const float l = std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
        if (l > 1e-5f) { out[0] /= l; out[1] /= l; out[2] /= l; } else { out[0] = 0; out[1] = 0; out[2] = 1; }
    };
    std::vector<float> lit(size_t(W) * H * 3, -1.f);
    for (size_t t = 0; t + 2 < m.v.size(); t += 3) {
        const MeshVtx& A = m.v[t]; const MeshVtx& B = m.v[t + 1]; const MeshVtx& C = m.v[t + 2];
        // tangent / bitangent from the uv layout (u right, v down -> bitangent = -dP/dv)
        const float e1[3] = {B.x - A.x, B.y - A.y, B.z - A.z}, e2[3] = {C.x - A.x, C.y - A.y, C.z - A.z};
        const float du1 = B.u - A.u, dv1 = B.v - A.v, du2 = C.u - A.u, dv2 = C.v - A.v, det = du1 * dv2 - du2 * dv1;
        if (std::fabs(det) < 1e-12f) continue;
        float Tg[3], Bt[3];
        for (int k = 0; k < 3; k++) { Tg[k] = (e1[k] * dv2 - e2[k] * dv1) / det; Bt[k] = -(e2[k] * du1 - e1[k] * du2) / det; }
        const float x0 = A.u * W, y0 = A.v * H, x1 = B.u * W, y1 = B.v * H, x2 = C.u * W, y2 = C.v * H;
        const int bx0 = std::max(0, int(std::floor(std::min({x0, x1, x2}))) - 1), bx1 = std::min(W - 1, int(std::ceil(std::max({x0, x1, x2}))) + 1);
        const int by0 = std::max(0, int(std::floor(std::min({y0, y1, y2}))) - 1), by1 = std::min(H - 1, int(std::ceil(std::max({y0, y1, y2}))) + 1);
        const float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
        if (std::fabs(area) < 1e-6f || (bx1 - bx0) * (by1 - by0) > 4 * 1024 * 1024) continue;
        for (int y = by0; y <= by1; y++)
            for (int x = bx0; x <= bx1; x++) {
                const float px = x + 0.5f, py = y + 0.5f;
                float w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / area, w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / area, w0 = 1.f - w1 - w2;
                const float eps = -1.5f / std::max(1.f, std::sqrt(std::fabs(area)));   // a texel of slack (edges)
                if (w0 < eps || w1 < eps || w2 < eps) continue;
                float n[3] = {A.nx * w0 + B.nx * w1 + C.nx * w2, A.ny * w0 + B.ny * w1 + C.ny * w2, A.nz * w0 + B.nz * w1 + C.nz * w2};
                float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]); if (nl < 1e-6f) continue;
                for (float& c : n) c /= nl;
                float tg[3], bt[3];   // Gram-Schmidt against n
                float d = Tg[0] * n[0] + Tg[1] * n[1] + Tg[2] * n[2];
                for (int k = 0; k < 3; k++) tg[k] = Tg[k] - n[k] * d;
                float tl = std::sqrt(tg[0] * tg[0] + tg[1] * tg[1] + tg[2] * tg[2]); if (tl < 1e-6f) continue;
                for (float& c : tg) c /= tl;
                bt[0] = n[1] * tg[2] - n[2] * tg[1]; bt[1] = n[2] * tg[0] - n[0] * tg[2]; bt[2] = n[0] * tg[1] - n[1] * tg[0];
                if (bt[0] * Bt[0] + bt[1] * Bt[1] + bt[2] * Bt[2] < 0) for (float& c : bt) c = -c;   // mirrored uvs
                float ts[3];
                sampleN((x + 0.5f) / W, (y + 0.5f) / H, ts);
                float o[3];
                for (int k = 0; k < 3; k++) o[k] = tg[k] * ts[0] + bt[k] * ts[1] + n[k] * ts[2];
                const float wn[3] = {R[0] * o[0] + R[1] * o[1] + R[2] * o[2], R[3] * o[0] + R[4] * o[1] + R[5] * o[2], R[6] * o[0] + R[7] * o[1] + R[8] * o[2]};
                // only the bumps: the light with the map's normal / the light with the surface's own normal (the
                // vertex lighting adds the surface's part at run time, so a turning model keeps its sun)
                const float gn[3] = {R[0] * n[0] + R[1] * n[1] + R[2] * n[2], R[3] * n[0] + R[4] * n[1] + R[5] * n[2], R[6] * n[0] + R[7] * n[1] + R[8] * n[2]};
                float c[3] = {amb[0], amb[1], amb[2]}, g[3] = {amb[0], amb[1], amb[2]};
                for (const KeyDir& kd : keys) {
                    const float dd = std::max(0.f, wn[0] * kd.x + wn[1] * kd.y + wn[2] * kd.z), dg = std::max(0.f, gn[0] * kd.x + gn[1] * kd.y + gn[2] * kd.z);
                    c[0] += dd * kd.r; c[1] += dd * kd.g; c[2] += dd * kd.b;
                    g[0] += dg * kd.r; g[1] += dg * kd.g; g[2] += dg * kd.b;
                }
                float* L = &lit[(size_t(y) * W + x) * 3];
                for (int q = 0; q < 3; q++) L[q] = std::min(1.6f, c[q] / std::max(0.15f, g[q]));
            }
    }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const float* L = &lit[(size_t(y) * W + x) * 3];
            const float f[3] = {L[0] < 0 ? 1.f : L[0], L[0] < 0 ? 1.f : L[1], L[0] < 0 ? 1.f : L[2]};
            uint32_t& px = albedo->img.px[size_t(y) * PW + x];
            uint32_t o = px & 0xFF000000u;
            for (int k = 0; k < 3; k++) o |= uint32_t(std::min(255.f, float((px >> (k * 8)) & 255) * f[k])) << (k * 8);
            px = o;
        }
}

// What the loader thread hands to the game thread.
struct Loaded {
    LONG gen = 0;
    std::string id;
    bool ok = false;
    StageDef def;
    std::vector<Picture> layerPics;   // per def.layers
    // per def.layers: >= 0 = the layer whose picture this one shares (same image file, read once; TheSplitScreenGuy 2026-12-17:
    // Steelrise's 10 decks each used by 9 layers made 80 extra 4096 x 2048 pages, a 19 s freeze at load)
    std::vector<int> picOf;
    const Picture& Pic(size_t i) const { return i < picOf.size() && picOf[i] >= 0 ? layerPics[size_t(picOf[i])] : layerPics[i]; }
    std::vector<videolayer::ClipPtr> clips;        // per def.layers: a video layer's film (null otherwise, or when it can't play)
    std::vector<std::vector<Picture>> slopePics;   // per def.layers: 4 slope pictures (+x, -x, +y, -y) of a "normals" layer
    std::vector<std::shared_ptr<Mesh>> meshes;     // per def.layers: a model layer's triangles (null otherwise)
    Picture floorPic;
    std::shared_ptr<stagesnd::Set> snd;            // its sound files, read ahead
};
// Auto normal map (TheSplitScreenGuy 2026-12-05): height = brightness x alpha, smoothed, its slopes give a normal per pixel; the
// sideways parts become 4 pictures (white, alpha = how much the pixel faces right / left / up / down), drawn over
// the layer each frame by EmitNormals with the lights in the vertex colours.
void MakeSlopes(const Picture& p, std::vector<Picture>* out) {
    out->assign(4, Picture());
    if (!p.ok || !p.w || !p.h) return;
    const int w = int(p.w), h = int(p.h), W = int(p.img.width);
    // height = a dome from the shapes' outline (the alpha blurred wide, several times: a rounded bevel ~kBevel pixels
    // in from every edge) + the brightness for the detail inside (smoothed a little)
    std::vector<float> A(size_t(w) * h), Lm(size_t(w) * h), T(size_t(w) * h), S(size_t(w) * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t c = p.img.px[size_t(y) * W + x];
            A[size_t(y) * w + x] = float(c >> 24) / 255.f;
            Lm[size_t(y) * w + x] = (0.30f * float(c & 255) + 0.59f * float((c >> 8) & 255) + 0.11f * float((c >> 16) & 255)) / 255.f;
        }
    auto at = [&](const std::vector<float>& v, int x, int y) { return v[size_t(std::max(0, std::min(h - 1, y))) * w + std::max(0, std::min(w - 1, x))]; };
    auto blur = [&](std::vector<float>& v, int r) {   // box blur r, rows then columns
        for (int y = 0; y < h; y++) { for (int x = 0; x < w; x++) { float s = 0; for (int k = -r; k <= r; k++) s += at(v, x + k, y); T[size_t(y) * w + x] = s / float(2 * r + 1); } }
        for (int y = 0; y < h; y++) { for (int x = 0; x < w; x++) { float s = 0; for (int k = -r; k <= r; k++) s += at(T, x, y + k); v[size_t(y) * w + x] = s / float(2 * r + 1); } }
    };
    constexpr int kBevel = 6;
    std::vector<float> D = A;
    for (int i = 0; i < 3; i++) blur(D, kBevel / 2);
    blur(Lm, 1);
    for (size_t i = 0; i < S.size(); i++) S[i] = std::sqrt(std::max(0.f, D[i])) * 0.9f + Lm[i] * A[i] * 0.35f;
    for (Picture& q : *out) { q.w = p.w; q.h = p.h; q.img.width = p.w; q.img.height = p.h; q.img.px.assign(size_t(w) * h, 0u); q.ok = true; }
    constexpr float kStrength = 6.f;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const float gx = (at(S, x + 1, y) - at(S, x - 1, y)) * 0.5f, gy = (at(S, x, y - 1) - at(S, x, y + 1)) * 0.5f;   // y up
            float nx = -gx * kStrength, ny = -gy * kStrength;
            const float l = std::sqrt(nx * nx + ny * ny + 1.f);
            nx /= l; ny /= l;
            const float a = float(p.img.px[size_t(y) * W + x] >> 24) / 255.f;
            const float v[4] = {std::max(0.f, nx), std::max(0.f, -nx), std::max(0.f, ny), std::max(0.f, -ny)};
            for (int k = 0; k < 4; k++)
                (*out)[size_t(k)].img.px[size_t(y) * w + x] = uint32_t(std::lround(std::min(1.f, v[k] * 1.4f) * a * 255.f)) << 24 | 0xFFFFFFu;
        }
}
Loaded* volatile g_done = nullptr;    // finished load, taken by the game thread
volatile LONG g_loading = 0;
LONG g_loadedGen = 0;                 // game thread: generation whose load was applied (or started)

// The films of its video layers. Layers with the same film and settings share one. No still picture: the film's first frame is it.
void LoadClips(Loaded* L, const std::wstring& dir) {
    L->clips.resize(L->def.layers.size());
    for (size_t i = 0; i < L->def.layers.size(); i++) {
        const LayerDef& ld = L->def.layers[i];
        if (ld.video.empty() || !ld.visible) continue;
        if (!videolayer::ValidFile(ld.video)) { Logf("customstage: %s: video name not valid (a plain name.avi)", L->id.c_str()); continue; }
        const videolayer::Options& a = ld.videoOpt;
        for (size_t q = 0; q < i && !L->clips[i]; q++) {
            const LayerDef& o = L->def.layers[q]; const videolayer::Options& b = o.videoOpt;
            if (L->clips[q] && o.video == ld.video && a.loop == b.loop && a.speed == b.speed && a.start == b.start && a.loopFrom == b.loopFrom && a.loopTo == b.loopTo) L->clips[i] = L->clips[q];
        }
        gfx::Image first;
        const bool still = L->Pic(i).ok;
        if (!L->clips[i]) L->clips[i] = videolayer::Open(dir + L"\\" + Widen(ld.video), a, still ? nullptr : &first);
        if (still || !L->clips[i]) continue;
        if (first.px.empty()) {                    // (shared: its first layer has the picture)
            for (size_t q = 0; q < i; q++) if (L->clips[q] == L->clips[i] && L->Pic(q).ok) { L->picOf[i] = L->picOf[q] >= 0 ? L->picOf[q] : int(q); break; }
            continue;
        }
        Picture& p = L->layerPics[i];
        L->picOf[i] = -1;
        p.w = first.width; p.h = first.height; p.img = std::move(first); p.ok = true;
    }
}

// Reads and decodes a stage's files into L (any thread but the game's: no D3D).
void LoadFiles(Loaded* L) {
    HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* f = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    const std::wstring dir = StagesDir() + L"\\" + Widen(L->id);
    std::string text;
    if (ReadFileAll(dir + L"\\stage.json", &text) && ParseStage(text, &L->def)) {
        L->ok = true;
        {
            std::vector<std::wstring> snds;
            if (ValidFile(L->def.ambFile)) snds.push_back(dir + L"\\" + Widen(L->def.ambFile));
            for (const TrigDef& t : L->def.triggers) for (const FxDef& fx : t.fx)
                if (fx.kind == 8 && ValidFile(fx.file)) snds.push_back(dir + L"\\" + Widen(fx.file));
            L->snd = stagesnd::Read(snds);
        }
        L->layerPics.resize(L->def.layers.size());
        L->picOf.assign(L->def.layers.size(), -1);
        std::map<std::string, int> firstUse;   // image file -> the first layer reading it (not one baking light into it)
        int shared = 0;
        constexpr size_t kMaxStagePx = size_t(384) << 20;   // 1.5 GB decoded (somebody else's stage: 256 tiny files can hold 16 GB)
        size_t picPx = 0;
        for (size_t i = 0; i < L->def.layers.size(); i++) {
            const LayerDef& ld = L->def.layers[i];
            if (!f || !ValidFile(ld.image)) continue;
            const bool bakes = !ld.model.empty() && (ValidFile(ld.normalMap) || ValidFile(ld.heightMap));   // (BakeNormals writes into it)
            if (!bakes) {
                auto it = firstUse.find(ld.image);
                if (it != firstUse.end()) { L->picOf[i] = it->second; shared++; continue; }
                firstUse[ld.image] = int(i);
            }
            if (picPx > kMaxStagePx) { Logf("customstage: %s: pictures over the memory limit, %s left out", L->id.c_str(), ld.image.c_str()); continue; }
            const bool got = Decode(f, dir + L"\\" + Widen(ld.image), &L->layerPics[i]);
            picPx += L->layerPics[i].img.px.size();
            if (!got)
                Logf("customstage: %s: image %s could not be read", L->id.c_str(), ld.image.c_str());
        }
        if (shared) Logf("customstage: %s: %d layers share a picture with another layer (read and uploaded once)", L->id.c_str(), shared);
        LoadClips(L, dir);
        if (f && ValidFile(L->def.floorImage)) Decode(f, dir + L"\\" + Widen(L->def.floorImage), &L->floorPic);
        L->slopePics.resize(L->def.layers.size());
        for (size_t i = 0; i < L->def.layers.size(); i++)
            if (L->def.layers[i].normals && L->def.layers[i].visible && L->def.layers[i].model.empty()) MakeSlopes(L->Pic(i), &L->slopePics[i]);
        L->meshes.resize(L->def.layers.size());
        for (size_t i = 0; i < L->def.layers.size(); i++) {
            const LayerDef& ld = L->def.layers[i];
            if (ld.model.empty() || !ld.visible) continue;
            std::string obj;
            auto m = std::make_shared<Mesh>();
            if (!ValidModel(ld.model) || !ReadFileAll(dir + L"\\" + Widen(ld.model), &obj) || !ParseObj(obj, m.get())) {
                Logf("customstage: %s: model %s could not be read", L->id.c_str(), ld.model.c_str());
                continue;
            }
            for (const std::string& pf : ld.poses) {   // its other shapes, tagged (EmitModel draws the one shown now)
                Mesh pm; std::string ptxt;
                if (!ValidModel(pf) || !ReadFileAll(dir + L"\\" + Widen(pf), &ptxt) || !ParseObj(ptxt, &pm)) {
                    Logf("customstage: %s: pose model %s could not be read", L->id.c_str(), pf.c_str());
                    continue;
                }
                if (pm.v.size() * size_t(m->poses) != m->v.size()) L->def.layers[i].poseBlend = false;   // (shapes of different sizes can't blend)
                for (MeshVtx& v : pm.v) { v.fr = m->poses; m->v.push_back(v); }
                m->rad = std::max(m->rad, pm.rad);
                m->poses++;
            }
            Picture nrm, hgt;
            if (f && ValidFile(ld.normalMap)) Decode(f, dir + L"\\" + Widen(ld.normalMap), &nrm);
            if (f && ValidFile(ld.heightMap) && !nrm.ok) Decode(f, dir + L"\\" + Widen(ld.heightMap), &hgt);
            if (L->layerPics[i].ok && (nrm.ok || hgt.ok)) {
                float R[9];
                RotMat(ld.yaw, ld.pitch, ld.roll, R);
                BakeNormals(*m, nrm.ok ? &nrm : nullptr, hgt.ok ? &hgt : nullptr, ld.bump, R, L->def.lights, &L->layerPics[i]);
            }
            Logf("customstage: %s: model %s: %zu triangles%s", L->id.c_str(), ld.model.c_str(), m->v.size() / 3,
                 nrm.ok ? ", normal map baked" : hgt.ok ? ", height map baked" : "");
            L->meshes[i] = m;
        }
    } else {
        Logf("customstage: %s: stage.json missing or not valid", L->id.c_str());
    }
    if (f) f->Release();
    if (SUCCEEDED(co)) CoUninitialize();
}
DWORD WINAPI LoaderThread(void* arg) {
    auto* L = static_cast<Loaded*>(arg);
    try { LoadFiles(L); } catch (...) { L->ok = false; Logf("customstage: %s could not be loaded (out of memory?)", L->id.c_str()); }
    InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&g_done), L);
    InterlockedExchange(&g_loading, 0);
    return 0;
}

// ---- textures (game thread) -------------------------------------------------------------------------------
// The engine can't free a texture slot, so slots are reused for images of the same (power-of-two) size.
const uint32_t kPool[] = {0xFDD, 0xFDE, 0xFDF, 0xFE0, 0xFE1, 0xFE2, 0xFE3, 0xFE4, 0xFE5, 0xFE6, 0xFE7,
                          0xFC4, 0xFC5, 0xFC6, 0xFC7, 0xFCE, 0xFCF, 0xFF6, 0xFF7, 0xFF8, 0xFF9, 0xFFA, 0xFFB, 0xFFC};   // (0xFFD: stageui's custom-stage atlas)
constexpr int kPoolN = int(sizeof(kPool) / sizeof(kPool[0]));
struct Slot { void* obj = nullptr; uint32_t w = 0, h = 0; bool used = false, taken = false; gfx::Image img; int checks = 99, calls = 0;
              uint32_t row = 0; bool writing = false; };   // (an ext page's re-write in bands: KeepTextures)
Slot g_slot[kPoolN];

// A page put into a slot of another size: padded (its top-left kept) when the slot is as big each way, else
// box-resampled to the slot's size. The layers' uvs are fractions of the page, worked out after this, so they hold.
void FitTo(gfx::Image& img, uint32_t w, uint32_t h) {
    if (img.width == w && img.height == h) return;
    gfx::Image o; o.width = w; o.height = h; o.px.assign(size_t(w) * h, 0);
    if (w >= img.width && h >= img.height) {
        for (uint32_t y = 0; y < img.height; y++)
            memcpy(&o.px[size_t(y) * w], &img.px[size_t(y) * img.width], img.width * 4);
    } else {
        for (uint32_t y = 0; y < h; y++) {
            const uint32_t y0 = uint32_t(uint64_t(y) * img.height / h), y1 = std::max(y0 + 1, uint32_t(uint64_t(y + 1) * img.height / h));
            for (uint32_t x = 0; x < w; x++) {
                const uint32_t x0 = uint32_t(uint64_t(x) * img.width / w), x1 = std::max(x0 + 1, uint32_t(uint64_t(x + 1) * img.width / w));
                uint64_t s[4] = {}; uint32_t n = 0;
                for (uint32_t sy = y0; sy < y1 && sy < img.height; sy++)
                    for (uint32_t sx = x0; sx < x1 && sx < img.width; sx++, n++) {
                        const uint32_t c = img.px[size_t(sy) * img.width + sx];
                        for (int k = 0; k < 4; k++) s[k] += (c >> (8 * k)) & 0xFF;
                    }
                uint32_t c = 0;
                for (int k = 0; k < 4; k++) c |= uint32_t(n ? s[k] / n : 0) << (8 * k);
                o.px[size_t(y) * w + x] = c;
            }
        }
    }
    img = std::move(o);
}
// pass 0: a free slot of the page's size; 1: a slot not made yet; 2: the smallest free slot it fits in (padded);
// 3: the biggest free slot (scaled down). (2026-12-07, Ringworld Dusk's Valley gone: after other stages had made
// every slot in sizes of their own, a page of a new size found none and its layers weren't drawn.)
int PlaceTexture(gfx::Image& img, int pass) {
    int pick = -1;
    if (pass == 0)
        for (int i = 0; i < kPoolN && pick < 0; i++)
            if (!g_slot[i].used && g_slot[i].obj && g_slot[i].w == img.width && g_slot[i].h == img.height) pick = i;
    if (pass == 1)
        for (int i = 0; i < kPoolN && pick < 0; i++)
            if (!g_slot[i].used && !g_slot[i].obj && !g_slot[i].taken) {
                void* o = gfx::EngineTexture(kPool[i]);
                if (o) { g_slot[i].taken = true; continue; }   // someone else's
                o = gfx::CreateTexture(kPool[i], img.width, img.height);
                if (!o) { g_slot[i].taken = true; continue; }
                g_slot[i].obj = o; g_slot[i].w = img.width; g_slot[i].h = img.height;
                pick = i;
            }
    if (pass == 2)
        for (int i = 0; i < kPoolN; i++)
            if (!g_slot[i].used && g_slot[i].obj && g_slot[i].w >= img.width && g_slot[i].h >= img.height &&
                (pick < 0 || uint64_t(g_slot[i].w) * g_slot[i].h < uint64_t(g_slot[pick].w) * g_slot[pick].h)) pick = i;
    if (pass == 3)
        for (int i = 0; i < kPoolN; i++)
            if (!g_slot[i].used && g_slot[i].obj &&
                (pick < 0 || uint64_t(g_slot[i].w) * g_slot[i].h > uint64_t(g_slot[pick].w) * g_slot[pick].h)) pick = i;
    if (pick < 0) return -1;
    if (pass >= 2) {
        Logf("customstage: a %ux%u page put in a %ux%u slot (%s)", img.width, img.height, g_slot[pick].w, g_slot[pick].h,
             pass == 2 ? "padded" : "scaled down");
        FitTo(img, g_slot[pick].w, g_slot[pick].h);
    }
    Slot& s = g_slot[pick];
    s.used = true;
    s.img = img;
    s.checks = 0; s.calls = 0;
    gfx::Write(s.obj, s.img);
    return pick;
}
// ---- extended ids (2026-12-08): gfx::InstallExt serves ids 0x1000..0xFFFE from the mod's own table, so every page
// gets an exact-size texture of its own, released (a few frames later) when another stage is applied. Ids roll on
// through the range so a new stage never reuses ids the old one's last frames may still draw. The pool above stays
// as the fallback when the hook can't go in.
constexpr uint32_t kScratchId = 0xFDD;   // kPool[0]: the engine slot borrowed to make / release loose textures
std::vector<Slot> g_extSlot;             // this stage's pages (Slot::w = the ext id)
volatile LONG g_nextExt = LONG(gfx::kExtFirst);
// n ids in a row (the Danger Room preload's worker reserves its pages' ids: interlocked)
uint32_t ReserveExt(size_t n) {
    for (;;) {
        const LONG cur = g_nextExt;
        LONG first = cur;
        if (uint32_t(first) + n > gfx::kExtEnd) first = LONG(gfx::kExtFirst);
        if (InterlockedCompareExchange(&g_nextExt, first + LONG(n), cur) == cur) return uint32_t(first);
    }
}
uint32_t NewExtId(size_t) { return ReserveExt(1); }
int PlaceExt(const gfx::Image& img) {   // -> the ext id, or -1
    void* o = gfx::CreateLoose(img.width, img.height, kScratchId);
    if (!o) return -1;
    Slot s;
    s.obj = o; s.w = NewExtId(1); s.h = 0; s.used = true; s.img = img; s.checks = 0; s.calls = 0;
    gfx::Write(o, s.img);
    gfx::SetExt(s.w, o);
    g_extSlot.push_back(std::move(s));
    return int(g_extSlot.back().w);
}
void DropExt() {
    for (Slot& s : g_extSlot) gfx::QueueExtRelease(s.w);
    g_extSlot.clear();
}

void KeepTextures() {   // a first write can fail to stick (atmos EnsureOneTex): written again a few times
    gfx::PumpExt(simul::Drawing(), kScratchId);
    // Ext pages are re-written in bands of ~4 MB a call (2026-12-18, Danger Room preload: a whole 4096 page, 64 MB,
    // in one call was a 20-40 ms hitch every 20 frames for a while after each stage switch).
    for (Slot& s : g_extSlot) {
        if (!s.writing) continue;
        if (gfx::ExtTexture(s.w) != s.obj || s.img.px.empty()) { s.writing = false; return; }
        const uint32_t r = gfx::WriteRows(s.obj, s.img, s.row, std::max<uint32_t>(16, (4u << 20) / (s.img.width * 4)));
        if (r == gfx::kWriteFailed || r >= s.img.height) { s.writing = false; if (s.checks >= 6) s.img = gfx::Image(); }
        else s.row = r;
        return;
    }
    static size_t nextExt = 0;
    for (size_t n = 0; n < g_extSlot.size(); n++) {
        const size_t i = (nextExt + n) % g_extSlot.size();
        Slot& s = g_extSlot[i];
        if (s.checks >= 6 || gfx::ExtTexture(s.w) != s.obj) continue;
        if (++s.calls % 20 != 0) continue;
        s.checks++;
        nextExt = (i + 1) % g_extSlot.size();
        if (s.img.px.empty()) { s.checks = 6; continue; }
        s.writing = true; s.row = 0;   // (bands from the next call)
        return;
    }
    // At most one texture a call (2026-12-06, Ashen Crown perf): every slot used to come due on the same call, so a
    // stage of 15 pages re-uploaded all of them (~150 MB) at once - six times - a 40 ms hitch each after a load.
    static int next = 0;
    for (int n = 0; n < kPoolN; n++) {
        const int i = (next + n) % kPoolN;
        Slot& s = g_slot[i];
        if (!s.used || !s.obj || s.checks >= 6) continue;
        if (gfx::EngineTexture(kPool[i]) != s.obj) continue;
        if (++s.calls % 20 != 0) continue;
        s.checks++;
        gfx::Write(s.obj, s.img);
        if (s.checks >= 6) s.img = gfx::Image();   // the last re-write: its copy no longer needed (~150 MB on a big stage)
        next = (i + 1) % kPoolN;
        return;
    }
}

// ---- what the draw thread draws ----------------------------------------------------------------------------
struct DrawLayer {
    uint32_t tex = 0; float bu = 0, bv = 0, u1 = 1, v1 = 1, wTex = 0, hTex = 0;   // bu / bv: the picture's corner in its atlas
    bool flipX = false, flipY = false;      // (LayerDef) mirrored
    float depth = -1; float x = 0, y = 0, scale = 1, sx = 1, sy = 1; uint32_t alpha = 255; bool repeat = true, overFloor = false, isFloor = false, underFloor = false, floorCut = false, fxLight = false, noHaze = false;
    uint32_t mark = 0;                      // the vertices' offset-colour alpha byte: kNoMoveLight | kNoShadow | kShadowFloor
    float shadowFoot = -1.f;                // a wall's painted floor seam, picture rows from its bottom (LayerDef; PublishShadow)
    std::shared_ptr<const WallMask> wallMask;   // ... its solid pixels and seam steps (BuildWallMask; null = no seam)
    int frames = 1, cols = 1;               // u1 / v1 = one frame's size in the texture
    float hu = 0, hv = 0;                   // half a texel: a sheet's frames are sampled inside their own cell
    std::vector<int> endMs;                 // cumulative frame ends (empty = still); endMs.back() = the loop's length
    std::vector<uint16_t> order;            // frame -> cell (LayerDef::order; empty: the frame's own cell)
    std::vector<LayerDef::CellBox> boxes;   // LayerDef::boxes (texels of the sheet); pgw / pgh: its atlas page's size
    float pgw = 1, pgh = 1, picKy = 1;    // picKy: Picture::ky (the "auto" wall mask's rows are the loaded picture's)
    float streak = 0;                       // a trigger's "streak" (0..1): drawn as torn, sideways-shifted rows (EmitLayerIn)
    float scrollX = 0, scrollY = 0; bool repeatY = false;
    float repShiftX = 0, repShiftY = 0;   // (LayerDef)
    float gapX = 0;                         // picture pixels between repeated copies (LayerDef::gapX)
    float bob = 0, bobT = 4, bobPhase = 0, bobFrom = 0, angle = 0, spin = 0;
    float extrude = 0, extrudeShade = 0.55f;   // world units deep; the sides' brightness
    float tilt = 0;                            // degrees (LayerDef::tilt)
    bool extrudeSmooth = false;
    uint32_t rgb = 0xFFFFFF;                // tint x brightness (vertex colour)
    bool normals = false;                   // the slope pictures: texture, corner, uv scale against the layer's page
    float normalStr = 1.f;
    int normalLights = 0;                   // (LayerDef::normalLights)
    uint32_t ntex[4] = {}; float nbu[4] = {}, nbv[4] = {}, nsu[4] = {1, 1, 1, 1}, nsv[4] = {1, 1, 1, 1};
    int src = -1;                           // its index in the stage.json layers
    bool once = false, additive = false, noShake = false, atLanding = false;    // (LayerDef)
    float dropRate = 1.f;                   // (LayerDef; BuildFx)
    float keyDy = 0.f;                      // (BuildFx) the breaking floor's move, added to keyframed y too (2026-12-13: keys replaced y, so Mutant Hunting's drifting city stayed below)
    bool platform = false; float platformTop = 0.f; bool platformOff = false, sticky = false, noDrop = false, platAlways = false;   // (LayerDef; PublishPlatforms)
    std::vector<LayerDef::Box> solids; bool boxesMove = false;
    double t0 = 0;                         // its animation's start (NowMs; a trigger's "play")
    double ft0 = 0;                        // its frames' own start (a trigger's "playFrames"; 0 = with the animation)
    // a model layer: its triangles with uvs already in the atlas page, the model's placement
    std::shared_ptr<const Mesh> mesh;
    std::string label;                      // its layer's name (log)
    videolayer::ClipPtr video;              // a video layer's film (EmitLayer)
    float mz = 0, yaw = 0, pitch = 0, roll = 0, spinX = 0, spinY = 0, spinZ = 0, light = 0.5f;
    bool twoSided = false, depthTest = true, baked = false;
    float wave = 0, waveT = 6, waveStep = 30, uvSU = 0, uvSV = 0; bool keySlide = false;   // (LayerDef)
    float msx = 1, msy = 1, msz = 1;   // (LayerDef scaleX / Y / Z)
    std::vector<int> poseEnd;                           // cumulative ms per shape (empty: one shape)
    bool poseBlend = false;                             // blend each shape into the next (LayerDef poseBlend)
    float pulse = 0, pulseT = 1, pulsePhase = 0, pulsePow = 1;   // (LayerDef)
    float zoomGrow = 0, zoomGrowX = 0, zoomGrowY = 0, zoomGrowAtZ = 0, zoomGrowWide = 1, zoomDarkFrom = 0, zoomDarkTo = 0;   // (LayerDef)
    bool zoomGrowZ = false; int zoomDark = -1;
    bool tile = false;                                  // fold ru / rv into its picture (uvs past 0..1 / scrolling)
    float mbu = 0, mbv = 0, msu = 0, msv = 0, mhu = 0, mhv = 0;   // its picture in the page: corner, size, half texel
    MPose pose;                 // its placement + motion (ModelWorld)
    std::shared_ptr<const std::vector<AnimDef>> anims;   // more animations ("anims"), swapped in by a trigger's "anim"
    std::vector<MPose> chain;   // its parents, the root first
};
struct DrawStage {
    std::string id;
    int base = 0x0B;
    uint32_t bg = 0xFFFFFF;
    int floorStyle = 1;
    uint32_t floorColor = 0xC8C8C8, floorTex = 0;
    float fu0 = 0, fv0 = 0, fu1 = 1, fv1 = 1, fwTex = 0, fhTex = 0, tile = 384.f, floorFar = 0.f;   // fu0 / fv0: the floor picture's corner in its atlas
    bool floorImage = false;
    float hazeAmt = 0.f, hazeZ0 = 0.f, hazeZ1 = -1.f;   // layer depths (LayerZ at the frame)
    bool shSet = false; float shAngle = 24.f, shHeight = 27.f, shDark = 1.f;   // (StageDef)
    int shFollowSrc = -1; bool shSunSet = false; float shSun[3] = {0, -1, 0};   // (StageDef shFollow: the layer's index)
    uint32_t ftColor = 0xFFFFFF; float ftAmount = 0.f, ftGlow = 0.f;            // (StageDef)
    std::wstring dir; std::string ambFile; float ambVol = 0.f;                   // the stage's folder (sounds); (StageDef)
    uint32_t hazeColor = 0;
    std::vector<DrawLayer> back, front;   // far to near
    int kit = -1;
    int cfg[stagecfg::kKeys] = {};
    std::vector<stagelight::Light> lights;
    struct DrawAnchor { int light; bool front; size_t layer; float ax, ay; };   // a light following a layer
    std::vector<DrawAnchor> anchors;
    std::vector<TrigDef> trig;              // triggers (layer names resolved)
    size_t nLayers = 0;                     // stage.json layers
    uint32_t whiteTex = 0; float wu = 0, wv = 0;   // a white texel (flashes)
    bool cycle = false; std::string cycleHome; std::vector<std::string> cycleList; float cycleSecs = 25.f; bool cycleRandom = false; float cycleFade = 0.6f;   // Danger Room (StageDef)
    float rfAmt = 0.f, rfFade = 220.f, rfRipple = 0.f, rfSquash = 0.4f; uint32_t rfColor = 0xB0C8E0;           // reflections (StageDef)
    bool fbOn = false; int fbHits = 2, fbHitsClash = 2, fbFloors = 3; float fbDrop = 3379.2f, fbLift = 900.f, fbGap = 0.8f, fbWait = 3.f, fbGrav = 0.45f;   // breaking floor (StageDef)
    bool noFloor = false; int noFloorFrom = 0; bool moves = false;   // (moves: a layer has "boxesMove")
    bool fbModels = false, fbRepeatY = false, fbPlatforms = false;   // (StageDef: opt-in "moveModels" / "repeatYPerFloor")
};
volatile LONG g_ovBase = -1, g_ovKit = -1;   // the overrides in force: the base stage a custom stage stands in for, its kit
std::shared_ptr<const DrawStage> g_draw;  // g_drawLock
SRWLOCK g_drawLock = SRWLOCK_INIT;
uint32_t g_whiteTex = 0;                  // 8 x 8 white (floors without an image)
LARGE_INTEGER g_t0 = {}, g_freq = {};     // the animation clock's start (Apply) / QPC frequency
// Trigger fire times (NowMs; < 0 = not fired this round): written by the game thread (conditions, TakeSnapshot) and
// the editor API, read by the draw thread. (8-byte aligned doubles: whole writes.)
// Simultaneous (2026-12-23, user: "each match runs its own stage triggers"): all of it once per match - Cell() is the one
// this thread works on: 0..2 = a Simultaneous match, 3 = a normal one (SetKey: TakeSnapshot on the game thread, Rewrite on
// the draw thread).
constexpr int kKeys = 4;
struct CellState {
    volatile double fire[kMaxTrig];
    volatile float fireX[kMaxTrig];
    double lieAt[6] = {}; bool lieWas[6] = {};
    volatile LONG trigReset = 0, fbForce = 0;
    volatile LONG fbFloor = 0, fbFalling = 0;
    volatile float fbYp = 0.f, fbLiftNow = 1.f;
    volatile double fightMs = -1;
    volatile double moveNow = 0, movePub = 0;   // "boxesMove" stages: the time the boxes were placed for, this game frame / the one before (the one being drawn)
    CellState() { for (volatile double& f : fire) f = -1.0; for (volatile float& x : fireX) x = 1e9f; }
} g_cells[kKeys];
thread_local int t_key = kKeys - 1;
CellState& Cell() { return g_cells[t_key]; }
volatile LONG g_stageSerial = 0;   // Publish: another stage (or a reloaded one) - every match's round state starts over
// "atLanding" layers (TheSplitScreenGuy 2026-12-13, COTA Ice on the Beach: the arcade's knockdown spray, 0x59AE0, comes up under the
// fighter who went down): the x of the fighter a "knockdown" trigger fired for (world units, as layer x), 1e9 = none.
// (Cell().fireX; lieAt: when each fighter last went down, game thread; trigReset: set by the API, the game thread clears the
// round's state)
// Breaking floor now (StageDef fb*): written by the game thread (RunFloorBreak), read by the draw thread (BuildFx).
// floor = breaks done this round; while falling, yp = the fall's height left (world units: the highest lifted fighter,
// never going up), from lift at the break down to 0 - the Hero Clash camera rides yp above its height (PartySetFallCam).
// (Cell().fbFloor / fbFalling / fbYp / fbLiftNow; fbForce: the editor's Fire on a "Floor break" trigger: break now)

std::shared_ptr<const DrawStage> CurrentDraw() {
    AcquireSRWLockShared(&g_drawLock);
    auto d = g_draw;
    ReleaseSRWLockShared(&g_drawLock);
    return d;
}

// Atlas packing (TheSplitScreenGuy 2026-12-05: more than 24 images): the stage's images share textures of up to kMaxTex
// square, shelf-packed tallest first with a 2-pixel gutter of repeated edge pixels (so filtering at a picture's
// edge sees its own edge, as a clamp would). A picture too big for a gutter gets a texture of its own.
struct AtlasRef { int page = -1; uint32_t x = 0, y = 0; };
struct AtlasPage { gfx::Image img; uint32_t w = 0, h = 0, shelfY = 0, shelfH = 0, cx = 0; };
constexpr uint32_t kGutter = 2;
std::vector<AtlasRef> PackAtlas(const std::vector<const Picture*>& pics, std::vector<AtlasPage>* pages) {
    std::vector<AtlasRef> ref(pics.size());
    std::vector<size_t> order;
    for (size_t i = 0; i < pics.size(); i++) if (pics[i] && pics[i]->ok) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return pics[a]->h > pics[b]->h; });
    std::vector<AtlasPage>& P = *pages;
    for (size_t i : order) {
        const Picture& p = *pics[i];
        const uint32_t cw = p.w + 2 * kGutter, ch = p.h + 2 * kGutter;
        if (cw > kMaxTex || ch > kMaxTex) {   // alone, no gutter
            AtlasPage pg; pg.w = p.w; pg.h = p.h; pg.shelfY = kMaxTex; P.push_back(pg);
            ref[i] = {int(P.size() - 1), 0, 0};
            continue;
        }
        int at = -1; uint32_t x = 0, y = 0;
        for (size_t k = 0; k < P.size() && at < 0; k++) {
            AtlasPage& pg = P[k];
            if (pg.shelfY >= kMaxTex) continue;   // a picture of its own
            if (pg.cx + cw <= kMaxTex && pg.shelfY + std::max(pg.shelfH, ch) <= kMaxTex && (ch <= pg.shelfH || pg.cx == 0)) {
                x = pg.cx; y = pg.shelfY; pg.cx += cw; pg.shelfH = std::max(pg.shelfH, ch); at = int(k);
            } else if (pg.shelfY + pg.shelfH + ch <= kMaxTex && cw <= kMaxTex) {   // a new shelf
                pg.shelfY += pg.shelfH; pg.shelfH = ch; pg.cx = cw; x = 0; y = pg.shelfY; at = int(k);
            }
            if (at >= 0) { pg.w = std::max(pg.w, x + cw); pg.h = std::max(pg.h, y + ch); }
        }
        if (at < 0) {
            AtlasPage pg; pg.cx = cw; pg.shelfH = ch; pg.w = cw; pg.h = ch; P.push_back(pg);
            at = int(P.size() - 1); x = 0; y = 0;
        }
        ref[i] = {at, x + kGutter, y + kGutter};
    }
    for (AtlasPage& pg : P) {
        pg.img.width = Pow2(pg.w); pg.img.height = Pow2(pg.h);
        pg.img.px.assign(size_t(pg.img.width) * pg.img.height, 0);
    }
    for (size_t i : order) {
        const Picture& p = *pics[i];
        AtlasPage& pg = P[ref[i].page];
        const bool gut = pg.shelfY < kMaxTex;
        const int g = gut ? int(kGutter) : 0;
        for (int y = -g; y < int(p.h) + g; y++) {
            const uint32_t sy = uint32_t(std::max(0, std::min(int(p.h) - 1, y)));
            for (int x = -g; x < int(p.w) + g; x++) {
                const uint32_t sx = uint32_t(std::max(0, std::min(int(p.w) - 1, x)));
                pg.img.px[size_t(ref[i].y + y) * pg.img.width + ref[i].x + x] = p.img.px[size_t(sy) * p.img.width + sx];
            }
        }
    }
    return ref;
}

// What a loaded stage becomes: the draw data, and (deferred) the atlas pages still to upload on reserved ext ids.
struct Composed {
    std::shared_ptr<DrawStage> d;
    std::vector<AtlasPage> pages;   // deferred: page k goes to ext id pageTex[k]
    std::vector<int> pageTex;
    uint32_t whiteTex = 0;          // -> g_whiteTex
};
// Builds the draw data from a load. deferred = false (game thread): the pages are placed and uploaded here, as
// before. deferred = true (2026-12-18, Danger Room preload; any thread, no D3D): every page gets a reserved ext id,
// the pages stay in c->pages for UploadPre to send a few rows a frame.
void Compose(Loaded* L, Composed* c, bool deferred) {
    std::shared_ptr<DrawStage> d;
    if (L->ok) {
        d = std::make_shared<DrawStage>();
        d->id = L->id; d->base = L->def.base; d->bg = L->def.bg;
        d->fbOn = L->def.fbOn; d->fbHits = L->def.fbHits; d->fbHitsClash = L->def.fbHitsClash; d->fbFloors = L->def.fbFloors; d->fbDrop = L->def.fbDrop; d->fbLift = L->def.fbLift; d->fbGap = L->def.fbGap; d->fbGrav = L->def.fbGrav; d->fbWait = L->def.fbWait;
        d->fbModels = L->def.fbModels; d->fbRepeatY = L->def.fbRepeatY; d->fbPlatforms = L->def.fbPlatforms; d->noFloor = L->def.noFloor; d->noFloorFrom = L->def.noFloorFrom;
        d->rfAmt = L->def.rfAmt; d->rfFade = L->def.rfFade; d->rfRipple = L->def.rfRipple; d->rfSquash = L->def.rfSquash; d->rfColor = L->def.rfColor;
        d->cycle = L->def.cycle; d->cycleHome = L->def.cycleHome; d->cycleList = L->def.cycleList; d->cycleSecs = L->def.cycleSecs; d->cycleRandom = L->def.cycleRandom; d->cycleFade = L->def.cycleFade;
        d->floorStyle = L->def.floorStyle; d->floorColor = L->def.floorColor; d->tile = L->def.floorTile; d->floorFar = L->def.floorFar;
        d->kit = L->def.kit; d->lights = L->def.lights;
        d->hazeAmt = L->def.hazeAmt; d->hazeColor = L->def.hazeColor;
        d->shSet = L->def.shSet; d->shAngle = L->def.shAngle; d->shHeight = L->def.shHeight; d->shDark = L->def.shDark;
    d->shSunSet = L->def.shSunSet; for (int q = 0; q < 3; q++) d->shSun[q] = L->def.shSun[q];
    if (!L->def.shFollow.empty()) {
        for (size_t q = 0; q < L->def.layers.size() && d->shFollowSrc < 0; q++)
            if (!L->def.layers[q].model.empty() && L->def.layers[q].id == L->def.shFollow) d->shFollowSrc = int(q);
        for (size_t q = 0; q < L->def.layers.size() && d->shFollowSrc < 0; q++)
            if (!L->def.layers[q].model.empty() && L->def.layers[q].name == L->def.shFollow) d->shFollowSrc = int(q);
        if (d->shFollowSrc < 0) Logf("customstage: shadow follow: no model layer \"%s\"", L->def.shFollow.c_str());
    }
        d->ftColor = L->def.ftColor; d->ftAmount = L->def.ftAmount; d->ftGlow = L->def.ftGlow;
        d->dir = StagesDir() + L"\\" + Widen(L->id); d->ambFile = L->def.ambFile; d->ambVol = L->def.ambVol;
        d->hazeZ0 = L->def.hazeFrom; d->hazeZ1 = L->def.hazeTo;   // (depths; LayerZ at the frame)
        memcpy(d->cfg, L->def.cfg, sizeof(d->cfg));
        int placed = 0, missing = 0;
        // every picture (layers, floor, the 8 x 8 white of a floor without an image) into shared atlas pages
        Picture white;
        white.w = white.h = 8; white.img.width = white.img.height = 8; white.img.px.assign(64, 0xFFFFFFFFu); white.ok = true;
        std::vector<const Picture*> pics;
        std::vector<int> sameAs(L->def.layers.size(), -1);   // a layer packed with another's copy of the same picture
        std::map<const Picture*, int> packedBy;
        for (size_t i = 0; i < L->def.layers.size(); i++) {
            const bool model = i < L->meshes.size() && L->meshes[i];
            const Picture* p = !L->def.layers[i].visible ? nullptr : model && !L->Pic(i).ok ? &white : &L->Pic(i);
            if (p && p != &white && p->ok) {
                auto it = packedBy.find(p);
                if (it != packedBy.end()) { sameAs[i] = it->second; p = nullptr; }
                else packedBy[p] = int(i);
            }
            pics.push_back(p);
        }
        pics.push_back(L->floorPic.ok ? &L->floorPic : &white);
        const size_t slopeAt = pics.size();   // then 4 slope pictures per layer (null when it has none)
        for (size_t i = 0; i < L->def.layers.size(); i++)
            for (int k = 0; k < 4; k++)
                pics.push_back(i < L->slopePics.size() && L->slopePics[i].size() == 4 && L->slopePics[i][size_t(k)].ok ? &L->slopePics[i][size_t(k)] : nullptr);
        const size_t whiteAt = pics.size();   // and a white one always (trigger flashes)
        size_t meshCorners = 0, meshPlaces = 0;
        const bool noWeld = !input::IniPath().empty() && GetPrivateProfileIntW(L"debug", L"noWeld", 0, input::IniPath().c_str()) != 0;
        pics.push_back(&white);
        std::vector<AtlasPage> pages;
        std::vector<AtlasRef> ref = PackAtlas(pics, &pages);
        for (size_t i = 0; i < sameAs.size(); i++) if (sameAs[i] >= 0) ref[i] = ref[size_t(sameAs[i])];
        std::vector<int>& pageTex = c->pageTex;
        pageTex.assign(pages.size(), -1);
        if (deferred) {
            const uint32_t first = ReserveExt(pages.size());
            for (size_t k = 0; k < pages.size(); k++) pageTex[k] = int(first + k);
        } else {
            if (gfx::InstallExt()) {
                for (size_t k = 0; k < pages.size(); k++) pageTex[k] = PlaceExt(pages[k].img);
                Logf("customstage: %s: %zu pages as ext textures 0x%X..", L->id.c_str(), pages.size(),
                     g_extSlot.empty() ? 0u : g_extSlot.front().w);
            }
            for (int pass = 0; pass < 4; pass++)
                for (size_t k = 0; k < pages.size(); k++)
                    if (pageTex[k] < 0) { const int s = PlaceTexture(pages[k].img, pass); if (s >= 0) pageTex[k] = int(kPool[s]); }
        }
        for (size_t i = 0; i < L->def.layers.size(); i++) {
            const LayerDef& ld = L->def.layers[i];
            const bool model = i < L->meshes.size() && L->meshes[i];
            const Picture& pic = model && !L->Pic(i).ok ? white : L->Pic(i);
            if (!ld.visible || !pic.ok) continue;
            if (!ld.model.empty() && !model) continue;   // its model didn't load (logged)
            if (ref[i].page < 0 || pageTex[ref[i].page] < 0) { missing++; continue; }
            const gfx::Image& pgi = pages[ref[i].page].img;
            DrawLayer dl;
            dl.src = int(i); if (i < L->clips.size()) dl.video = L->clips[i];
            dl.once = ld.once; dl.additive = ld.additive; dl.noShake = ld.noShake; dl.atLanding = ld.atLanding; dl.dropRate = ld.dropRate; dl.platform = ld.platform; dl.platformTop = ld.platformTop; dl.platformOff = ld.platformOff; dl.platAlways = ld.platAlways; dl.sticky = ld.sticky; dl.noDrop = ld.noDrop; dl.solids = ld.solids; dl.boxesMove = ld.boxesMove; d->moves = d->moves || (ld.boxesMove && (ld.platform || !ld.solids.empty()));
            if (model) {
                auto m = std::make_shared<Mesh>(*L->meshes[i]);
                const bool w = &pic == &white;
                // a frame sheet on a model (TheSplitScreenGuy 2026-12-07: Rimeforge's ash cards): the uvs map the first cell; EmitModel
                // shifts them to the frame shown (u1 / v1 = one cell)
                const int fr = w || !ld.order.empty() ? 1 : std::max(1, ld.frames), fc = std::max(1, std::min(fr, ld.cols)), frows = (fr + fc - 1) / fc;
                const float bu = float(ref[i].x) / pgi.width + (w ? 2.f / pgi.width : 0.f), bv = float(ref[i].y) / pgi.height + (w ? 2.f / pgi.height : 0.f);
                const float su = w ? 0.f : float(pic.w) / fc / pgi.width, sv = w ? 0.f : float(pic.h) / frows / pgi.height;
                if (fr > 1) {
                    dl.frames = fr; dl.cols = fc; dl.u1 = su; dl.v1 = sv;
                    int acc = 0;
                    for (int f = 0; f < fr; f++) { acc += ld.ms.empty() ? 100 : ld.ms[std::min<size_t>(f, ld.ms.size() - 1)]; dl.endMs.push_back(acc); }
                }
                const float hu = 0.5f / pgi.width, hv = 0.5f / pgi.height;   // kept half a texel inside the picture
                dl.msx = ld.scaleX; dl.msy = ld.scaleY; dl.msz = ld.scaleZ; dl.wave = ld.wave; dl.waveT = ld.waveT; dl.waveStep = ld.waveStep; dl.uvSU = ld.uvScrollU; dl.uvSV = ld.uvScrollV; dl.keySlide = ld.keySlide;
                dl.pulse = ld.pulse; dl.pulseT = ld.pulseT; dl.pulsePhase = ld.pulsePhase; dl.pulsePow = ld.pulsePow;
                dl.zoomGrow = ld.zoomGrow; dl.zoomGrowX = ld.zoomGrowX; dl.zoomGrowY = ld.zoomGrowY; dl.zoomGrowAtZ = ld.zoomGrowAtZ; dl.zoomGrowZ = ld.zoomGrowZ;
                dl.zoomGrowWide = ld.zoomGrowWide; dl.zoomDark = ld.zoomDark; dl.zoomDarkFrom = ld.zoomDarkFrom; dl.zoomDarkTo = ld.zoomDarkTo;
                dl.poseBlend = ld.poseBlend;
                if (m->poses > 1) {
                    int acc = 0;
                    for (int k = 0; k < m->poses; k++) {
                        acc += ld.poseMs.empty() ? 100 : ld.poseMs[std::min<size_t>(size_t(k), ld.poseMs.size() - 1)];
                        dl.poseEnd.push_back(acc);
                    }
                }
                dl.mbu = bu; dl.mbv = bv; dl.msu = su; dl.msv = sv; dl.mhu = hu; dl.mhv = hv;
                dl.tile = !w && (ld.uvScrollU != 0.f || ld.uvScrollV != 0.f || ld.keySlide);
                for (MeshVtx& v : m->v) {
                    v.ru = v.u; v.rv = v.v;
                    if (!w && (v.u < -0.002f || v.u > 1.002f || v.v < -0.002f || v.v > 1.002f)) dl.tile = true;
                    v.u = bu + std::max(hu, std::min(su - hu, v.u * su)); v.v = bv + std::max(hv, std::min(sv - hv, v.v * sv));
                    if (w) { v.u = bu; v.v = bv; }
                }
                if (ld.wave == 0.f && !noWeld) WeldMesh(m.get(), ld.poseBlend);   // [debug] noWeld=1 = off
                IndexMesh(m.get());
                meshCorners += m->v.size() / size_t(std::max(1, m->poses)); meshPlaces += size_t(m->nvi);
                dl.mesh = m; dl.label = ld.name;
                dl.tex = uint32_t(pageTex[ref[i].page]);
                dl.depth = ld.depth; dl.x = ld.x; dl.y = ld.y; dl.scale = ld.scale; dl.overFloor = ld.overFloor; dl.isFloor = ld.isFloor; dl.underFloor = ld.underFloor;
                dl.bob = ld.bob; dl.bobT = ld.bobT; dl.bobPhase = ld.bobPhase; dl.bobFrom = ld.bobFrom;
                dl.mz = ld.z; dl.yaw = ld.yaw; dl.pitch = ld.pitch; dl.roll = ld.roll; dl.spinX = ld.spinX; dl.spinY = ld.spin; dl.spinZ = ld.spinZ;
                dl.light = ld.light; dl.twoSided = ld.twoSided; dl.depthTest = ld.depthTest;
                {   // its pose, and its parents' (by id, root first; at most 8, no loops)
                    auto poseOf = [&](const LayerDef& q) {
                        MPose p;
                        p.depth = q.depth; p.x = q.x; p.y = q.y; p.z = q.z; p.scale = q.scale; p.yaw = q.yaw; p.pitch = q.pitch; p.roll = q.roll;
                        p.spinX = q.spinX; p.spinY = q.spin; p.spinZ = q.spinZ; p.bob = q.bob; p.bobT = q.bobT; p.bobPhase = q.bobPhase;
                        p.keys = q.keys; p.loop = q.loop; p.clock = q.clock; p.world = q.worldPose; p.once = q.once;
                        p.src = int(&q - L->def.layers.data());
                        float v[9]; SampleKeys(p, 0.0, v);
                        p.rest.x = v[0]; p.rest.y = v[1]; p.rest.z = v[2]; p.rest.yaw = v[3]; p.rest.pitch = v[4]; p.rest.roll = v[5]; p.rest.scale = v[6]; p.hasRest = true;
                        return p;
                    };
                    dl.pose = poseOf(ld);
                    if (!ld.anims.empty()) dl.anims = std::make_shared<const std::vector<AnimDef>>(ld.anims);
                    std::string pid = ld.parent;
                    std::vector<size_t> seen{i};
                    while (!pid.empty() && dl.chain.size() < 8) {
                        size_t f = SIZE_MAX;
                        for (size_t q = 0; q < L->def.layers.size(); q++)
                            if (!L->def.layers[q].model.empty() && L->def.layers[q].id == pid) { f = q; break; }
                        if (f == SIZE_MAX || std::find(seen.begin(), seen.end(), f) != seen.end()) break;
                        seen.push_back(f);
                        dl.chain.insert(dl.chain.begin(), poseOf(L->def.layers[f]));
                        pid = L->def.layers[f].parent;
                    }
                }
                dl.floorCut = ld.floorCut && ld.depth < 0 && L->def.floorStyle == 1;   // as pictures: perspective floor
                dl.noHaze = ld.noHaze;
                dl.fxLight = ld.fxLight;
                dl.mark = (ld.fxLight ? 0u : kNoMoveLight) | (!ld.shadows ? kNoShadow : 0u);
                dl.alpha = uint32_t(std::lround(ld.opacity * 255.f));
                auto ch = [&](int s) { return uint32_t(std::lround(((ld.tint >> s) & 0xFF) * ld.bright)) << s; };
                dl.rgb = ch(16) | ch(8) | ch(0);
                (dl.depth < 0 || ld.behind ? d->back : d->front).push_back(dl);
                placed++;
                continue;
            }
            const int rows = ((ld.order.empty() ? ld.frames : ld.cells) + ld.cols - 1) / ld.cols;
            dl.frames = ld.frames; dl.cols = ld.cols; dl.order = ld.order;
            dl.tex = uint32_t(pageTex[ref[i].page]); dl.u1 = float(pic.w) / ld.cols / pgi.width; dl.v1 = float(pic.h) / rows / pgi.height;
            dl.bu = float(ref[i].x) / pgi.width; dl.bv = float(ref[i].y) / pgi.height;
            dl.wTex = float(pic.w) / pic.kx / ld.cols; dl.hTex = float(pic.h) / pic.ky / rows; dl.picKy = pic.ky;   // (its file's size)
            if (!ld.boxes.empty()) {   // tight cells: the frame's size is frameW x frameH; EmitLayerIn picks the box
                dl.boxes = ld.boxes; dl.pgw = float(pgi.width) / pic.kx; dl.pgh = float(pgi.height) / pic.ky;
                dl.wTex = float(ld.boxW); dl.hTex = float(ld.boxH);
            }
            if (ld.frames > 1) {
                int acc = 0;
                for (int f = 0; f < ld.frames; f++) {
                    acc += ld.ms.empty() ? 100 : ld.ms[std::min<size_t>(f, ld.ms.size() - 1)];
                    dl.endMs.push_back(acc);
                }
            }
            dl.scrollX = ld.scrollX; dl.scrollY = ld.scrollY; dl.repeatY = ld.repeatY; dl.repShiftX = ld.repShiftX; dl.repShiftY = ld.repShiftY; dl.gapX = ld.repeat ? ld.gapX : 0.f;
            dl.extrude = ld.extrude * kUnitsPerTexel; dl.extrudeShade = ld.extrudeShade; dl.extrudeSmooth = ld.extrudeSmooth;
            dl.bob = ld.bob; dl.bobT = ld.bobT; dl.bobPhase = ld.bobPhase; dl.bobFrom = ld.bobFrom; dl.angle = ld.angle; dl.spin = ld.spin; dl.tilt = ld.tilt;
            {
                auto ch = [&](int s) { return uint32_t(std::lround(((ld.tint >> s) & 0xFF) * ld.bright)) << s; };
                dl.rgb = ch(16) | ch(8) | ch(0);
            }
            if (ld.frames > 1) { dl.hu = 0.5f / pgi.width; dl.hv = 0.5f / pgi.height; }
            dl.depth = ld.depth; dl.x = ld.x; dl.y = ld.y; dl.scale = ld.scale; dl.sx = ld.sx; dl.sy = ld.sy; dl.flipX = ld.flipX; dl.flipY = ld.flipY; dl.overFloor = ld.overFloor; dl.isFloor = ld.isFloor; dl.underFloor = ld.underFloor;
            if (!ld.keys.empty() || !ld.anims.empty()) { dl.pose.x = ld.x; dl.pose.y = ld.y; dl.pose.scale = ld.scale; dl.pose.keys = ld.keys; dl.pose.loop = ld.loop; }   // (a picture with keyframes)
            if (!ld.anims.empty()) dl.anims = std::make_shared<const std::vector<AnimDef>>(ld.anims);
            dl.floorCut = ld.floorCut && ld.depth < 0 && L->def.floorStyle == 1; dl.fxLight = ld.fxLight; dl.noHaze = ld.noHaze;
            dl.mark = (ld.fxLight ? 0u : kNoMoveLight) | (!ld.shadows ? kNoShadow : ld.shadowFloor ? kShadowFloor : 0u) | (ld.overFloor && ld.depth < 0 ? kOccluder : 0u);
            dl.alpha = uint32_t(std::lround(ld.opacity * 255.f)); dl.repeat = ld.repeat;
            dl.shadowFoot = ld.shadows && !ld.shadowFloor && (ld.shadowFoot > 0.f || ld.shadowFoot == -2.f) ? ld.shadowFoot : -1.f;
            if (dl.shadowFoot != -1.f) dl.wallMask = BuildWallMask(pic, ld, dl.shadowFoot);
            if (ld.normals) {
                bool all = true;
                for (int k = 0; k < 4 && all; k++) {
                    const AtlasRef& r = ref[slopeAt + i * 4 + size_t(k)];
                    if (r.page < 0 || pageTex[r.page] < 0) { all = false; break; }
                    const gfx::Image& sp = pages[r.page].img;
                    dl.ntex[k] = uint32_t(pageTex[r.page]);
                    dl.nbu[k] = float(r.x) / sp.width; dl.nbv[k] = float(r.y) / sp.height;
                    dl.nsu[k] = float(pgi.width) / sp.width; dl.nsv[k] = float(pgi.height) / sp.height;
                }
                dl.normals = all; dl.normalStr = ld.normalStr; dl.normalLights = ld.normalLights;
            }
            (dl.depth < 0 || ld.behind ? d->back : d->front).push_back(dl);
            placed++;
        }
        auto byDepth = [](const DrawLayer& a, const DrawLayer& b) { return a.depth < b.depth; };   // far first
        std::stable_sort(d->back.begin(), d->back.end(), byDepth);
        std::stable_sort(d->front.begin(), d->front.end(), byDepth);
        for (const StageDef::Anchor& a : L->def.anchors) {   // the layer by name (the first of that name that is drawn)
            bool found = false;
            for (int side = 0; side < 2 && !found; side++) {
                const std::vector<DrawLayer>& v = side ? d->front : d->back;
                for (size_t k = 0; k < v.size() && !found; k++)
                    if (v[k].src >= 0 && (L->def.layers[size_t(v[k].src)].name.empty() ? L->def.layers[size_t(v[k].src)].image : L->def.layers[size_t(v[k].src)].name) == a.layer) { d->anchors.push_back({a.light, side == 1, k, a.ax, a.ay}); found = true; }
            }
            if (!found) Logf("customstage: light %d: no drawn layer called \"%s\" to follow", a.light + 1, a.layer.c_str());
        }
        {
            const AtlasRef& fr = ref[slopeAt - 1];
            if (fr.page >= 0 && pageTex[fr.page] >= 0) {
                const gfx::Image& pgi = pages[fr.page].img;
                const Picture& fp = L->floorPic.ok ? L->floorPic : white;
                d->floorTex = uint32_t(pageTex[fr.page]); d->floorImage = L->floorPic.ok;
                d->fu0 = float(fr.x) / pgi.width; d->fv0 = float(fr.y) / pgi.height;
                d->fu1 = float(fp.w) / pgi.width; d->fv1 = float(fp.h) / pgi.height;
                if (!d->floorImage) { d->fu0 += 2.f / pgi.width; d->fv0 += 2.f / pgi.height; d->fu1 = d->fv1 = 0; }   // the white's middle
                d->fwTex = float(fp.w) / fp.kx; d->fhTex = float(fp.h) / fp.ky;
                if (!d->floorImage) c->whiteTex = d->floorTex;
            }
        }
        {
            const AtlasRef& wr = ref[whiteAt];
            if (wr.page >= 0 && pageTex[wr.page] >= 0) {
                const gfx::Image& pgi = pages[wr.page].img;
                d->whiteTex = uint32_t(pageTex[wr.page]);
                d->wu = (float(wr.x) + 4.f) / pgi.width; d->wv = (float(wr.y) + 4.f) / pgi.height;
            }
        }
        {   // triggers: layer names -> layers, "of" / "need" names -> triggers
            d->nLayers = L->def.layers.size();
            d->trig = L->def.triggers;
            auto nameOf = [&](size_t q) { const LayerDef& ld = L->def.layers[q]; return ld.name.empty() ? ld.image : ld.name; };
            auto trigAt = [&](const std::string& nm) {
                if (nm.empty()) return -1;
                for (size_t q = 0; q < d->trig.size(); q++) if (d->trig[q].name == nm) return int(q);
                return -1;
            };
            for (TrigDef& t : d->trig) {
                t.ofIdx = trigAt(t.of); t.needIdx = trigAt(t.need);
                if (!t.nearLayer.empty()) {
                    for (size_t q = 0; q < L->def.layers.size() && t.nearSrc < 0; q++) if (nameOf(q) == t.nearLayer) t.nearSrc = int(q);
                    if (t.nearSrc < 0) Logf("customstage: trigger \"%s\": no layer called \"%s\" to be near", t.name.c_str(), t.nearLayer.c_str());
                }
                if (t.when == 5 && t.ofIdx < 0) Logf("customstage: trigger \"%s\": no trigger called \"%s\" to follow", t.name.c_str(), t.of.c_str());
                for (FxDef& f : t.fx) {
                    if (f.kind != 0) continue;
                    // one "*" anywhere: "Rings*", "*(flame glow)", "Glow pods*light" (2026-12-15: only a last one worked)
                    const size_t star = f.layer.find('*');
                    const bool wild = star != std::string::npos;
                    const std::string pre = f.layer.substr(0, wild ? star : 0), post = wild ? f.layer.substr(star + 1) : std::string();
                    for (size_t q = 0; q < L->def.layers.size(); q++) {
                        const std::string nm = nameOf(q);
                        if (wild ? nm.size() >= pre.size() + post.size() && nm.compare(0, pre.size(), pre) == 0 && nm.compare(nm.size() - post.size(), post.size(), post) == 0
                                 : nm == f.layer) f.srcs.push_back(int(q));
                    }
                    if (f.srcs.empty()) Logf("customstage: trigger \"%s\": no layer called \"%s\"", t.name.c_str(), f.layer.c_str());
                }
            }
        }
        int used = 0;
        for (int t : pageTex) used += t >= 0;
        if (meshCorners) Logf("customstage: %s: models: %zu corners at %zu points%s", L->id.c_str(), meshCorners, meshPlaces, noWeld ? " (noWeld)" : "");
        Logf("customstage: stage \"%s\" (%s) %s: %d layers (%zu behind, %zu in front) on %d textures%s, base stage %02X", L->def.name.c_str(),
             L->id.c_str(), deferred ? "preloaded" : "loaded", placed, d->back.size(), d->front.size(), used, missing ? ", some layers have no texture slot" : "", d->base);
        if (deferred) c->pages = std::move(pages);
    }
    c->d = d;
}
// The game thread: the stage's camera limits for party.cpp, the old stage's textures let go.
void ReleaseOld(const Loaded* L) {
    g_liveMinW = L->ok ? L->def.minWidth : 0.f; g_liveRise = L->ok && L->def.camRise;
    g_liveMaxW = L->ok ? L->def.maxWidth : 0.f; g_liveStageW = L->ok ? L->def.stageWidth : 0.f; g_liveStageC = L->ok ? L->def.stageCenter : 0.f;
    InterlockedExchange(&g_liveSet, L->ok ? 1 : 0);
    for (Slot& s : g_slot) { s.used = false; s.img = gfx::Image(); }
    DropExt();   // (released a few frames later, PumpExt)
    g_whiteTex = 0;
}
void PlayVideos(const DrawStage* d) {   // the new stage's films start, the old one's stop (none: d null)
    std::vector<videolayer::ClipPtr> v;
    if (d) for (const auto* side : {&d->back, &d->front}) for (const DrawLayer& L : *side) if (L.video) v.push_back(L.video);
    videolayer::SetActive(v, &ReserveExt, kScratchId);
}
void Publish(std::shared_ptr<DrawStage> d, const std::shared_ptr<stagesnd::Set>& snd) {
    PlayVideos(d.get());
    if (d) stagesnd::Invalidate(snd);   // (a sound may have been replaced)
    QueryPerformanceCounter(&g_t0);   // animations start over with the stage
    for (CellState& c : g_cells) for (volatile double& f : c.fire) f = -1.0;   // (and its triggers, in every match)
    InterlockedIncrement(&g_stageSerial);
    AcquireSRWLockExclusive(&g_drawLock);
    g_draw = d;
    ReleaseSRWLockExclusive(&g_drawLock);
}
void Apply(Loaded* L) {
    ReleaseOld(L);
    Composed c;
    Compose(L, &c, false);
    g_whiteTex = c.whiteTex;
    Publish(c.d, L->snd);
}

// ---- Danger Room preload (2026-12-18, TheSplitScreenGuy: the switches between big stages froze up to ~1 s) -------------------
// Some seconds before a switch the next stage is read, decoded and composed (atlas pages packed) on a worker thread;
// the game thread then makes and fills its textures a few rows at a time (party.ini [dangerroom] preloadMs a frame).
// At the switch the finished stage only has to be published, and the old one's textures are let go.
double QpcMs() { LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); return double(t.QuadPart) * 1000.0 / double(f.QuadPart); }
struct PreLoad {
    Loaded* L = nullptr;            // (owned)
    Composed c;
    volatile LONG ready = 0;        // the worker is done with L / c
    double tStart = 0, msWorker = 0;
    // game thread: the upload
    size_t page = 0; uint32_t row = 0; void* obj = nullptr; int fails = 0, lost = 0;
    std::vector<Slot> slots;        // the uploaded pages (Slot::w = ext id)
    bool uploaded = false;
    LONG gen = -1;                  // the switch it is for (g_gen after it), -1 = not yet
    double upMs = 0, upWorst = 0, mkWorst = 0; int upFrames = 0;
};
PreLoad* g_pre = nullptr;                 // game thread
std::vector<PreLoad*> g_preDead;          // let go while their worker still ran
DWORD WINAPI PreloadThread(void* arg) {
    auto* P = static_cast<PreLoad*>(arg);
    const double t0 = QpcMs();
    try {
    LoadFiles(P->L);
    if (P->L->ok) {
        Compose(P->L, &P->c, true);
        P->L->layerPics.clear(); P->L->layerPics.shrink_to_fit();   // (the pages hold them now)
        P->L->slopePics.clear(); P->L->slopePics.shrink_to_fit();
        P->L->meshes.clear(); P->L->floorPic = Picture();
    }
    } catch (...) { P->L->ok = false; P->c = Composed(); Logf("customstage: %s could not be preloaded (out of memory?)", P->L->id.c_str()); }
    P->msWorker = QpcMs() - t0;
    InterlockedExchange(&P->ready, 1);
    return 0;
}
void FreePre(PreLoad* P) {   // game thread, ready: its textures let go (ids not drawn yet: QueueExtRelease's delay is plenty)
    if (P->obj) {
        if (P->page < P->c.pageTex.size()) gfx::SetExt(uint32_t(P->c.pageTex[P->page]), P->obj);
        P->slots.push_back(Slot()); P->slots.back().w = uint32_t(P->c.pageTex[P->page]);
        P->obj = nullptr;
    }
    for (Slot& s : P->slots) gfx::QueueExtRelease(s.w);
    delete P->L;
    delete P;
}
void DropPre(const char* why) {
    if (!g_pre) return;
    Logf("customstage: Danger Room preload of %s dropped (%s)", g_pre->L->id.c_str(), why);
    if (g_pre->ready) FreePre(g_pre); else g_preDead.push_back(g_pre);
    g_pre = nullptr;
}
bool StartPre(const std::string& id, int base) {
    if (g_pre) DropPre("another stage");
    if (!gfx::InstallExt()) return false;   // (the old engine-slot pool can't be filled ahead)
    auto* P = new PreLoad();
    P->L = new Loaded();
    P->L->id = id;
    P->tStart = QpcMs();
    if (base >= 0) P->L->def.base = base;   // (ParseStage overwrites it: set again in UsePre)
    HANDLE t = CreateThread(nullptr, 0, PreloadThread, P, 0, nullptr);
    if (!t) { delete P->L; delete P; return false; }
    SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL);
    CloseHandle(t);
    g_pre = P;
    Logf("customstage: Danger Room preload of %s started", id.c_str());
    return true;
}
// A few rows of the next page, until the frame's budget is spent (game thread, once a frame).
void UploadPre(double budgetMs) {
    for (size_t i = 0; i < g_preDead.size();)
        if (g_preDead[i]->ready) { FreePre(g_preDead[i]); g_preDead.erase(g_preDead.begin() + i); } else i++;
    PreLoad* P = g_pre;
    if (!P || !P->ready || P->uploaded) return;
    if (!P->L->ok) { P->uploaded = true; return; }
    const double t0 = QpcMs();
    std::vector<AtlasPage>& pages = P->c.pages;
    while (P->page < pages.size()) {
        gfx::Image& img = pages[P->page].img;
        const uint32_t id = uint32_t(P->c.pageTex[P->page]);
        if (!P->obj) {
            const double m0 = QpcMs();
            P->obj = gfx::CreateLoose(img.width, img.height, kScratchId);
            P->mkWorst = std::max(P->mkWorst, QpcMs() - m0);
            if (!P->obj) {
                if (++P->fails < 30) break;   // (again next frame)
                Logf("customstage: preload %s: page %zu (%ux%u) could not be made, drawn white", P->L->id.c_str(), P->page, img.width, img.height);
                P->lost++; P->fails = 0; P->page++; img = gfx::Image();
                continue;
            }
            P->row = 0; P->fails = 0;
            gfx::SetExt(id, P->obj);
        }
        const uint32_t r = gfx::WriteRows(P->obj, img, P->row, std::max<uint32_t>(16, (2u << 20) / (img.width * 4)));   // ~2 MB a band
        if (r == gfx::kWriteFailed) {
            if (++P->fails < 30) break;
            P->row = img.height;   // (KeepTextures' re-writes try again)
        } else P->row = r;
        if (P->row >= img.height) {
            Slot s;
            s.obj = P->obj; s.w = id; s.used = true; s.checks = 0; s.calls = 0;
            s.img = std::move(img);
            P->slots.push_back(std::move(s));
            P->obj = nullptr; P->fails = 0; P->page++;
        }
        if (QpcMs() - t0 >= budgetMs) break;
    }
    const double ms = QpcMs() - t0;
    P->upMs += ms; P->upWorst = std::max(P->upWorst, ms); P->upFrames++;
    if (P->page >= pages.size()) {
        P->uploaded = true;
        pages.clear(); pages.shrink_to_fit();
        Logf("customstage: Danger Room preload of %s ready: worker %.0f ms, %zu textures uploaded in %d frames (%.0f ms, worst frame %.1f ms, worst make %.1f ms)%s",
             P->L->id.c_str(), P->msWorker, P->slots.size(), P->upFrames, P->upMs, P->upWorst, P->mkWorst, P->lost ? ", some pages lost" : "");
    }
}
// The switch: the preloaded stage goes live (game thread; P ready and uploaded).
void UsePre(PreLoad* P, int base) {
    const double t0 = QpcMs();
    ReleaseOld(P->L);
    g_extSlot = std::move(P->slots);   // (KeepTextures re-writes them a few times, as a normal load's)
    g_whiteTex = P->c.whiteTex;
    if (P->c.d && base >= 0) P->c.d->base = base;
    Publish(P->c.d, P->L->snd);
    Logf("customstage: Danger Room switch to preloaded %s: %.1f ms (%.1f s after the preload started)", P->L->id.c_str(), QpcMs() - t0, (t0 - P->tStart) / 1000.0);
    P->slots.clear();
    delete P->L;
    delete P;
}

struct Snap { bool active = false, hyp = false; int key = kKeys - 1; };   // key: the match it shows (Cell)
// Per-frame outcome counts (draw thread), logged every 10 s while a custom stage is on: shows frames that fell back
// to the base stage (TheSplitScreenGuy 2026-12-05: Training flashed in during matches).
volatile LONG g_cntOk = 0, g_cntBox = 0, g_cntNoStage = 0, g_cntNoCam = 0, g_cntHypNoBox = 0, g_cntLate = 0, g_cntExc = 0, g_cntNorm = 0,
              g_cntFrontFallback = 0, g_cntNoFront = 0,   // front layers: put at the sprite block's end / left out
              g_cntSpliceDrop = 0;                        // 3D draws dropped from hyperbg's replayed base-stage block
int g_spliceN = 0;   // this frame: commands at the start that are hyperbg's replayed base-stage block (draw thread)
char g_diag[256];   // one "no base stage" frame's layout, written by the draw thread, logged by TakeSnapshot
volatile LONG g_diagReady = 0;
// Debug (2026-12-07, TheSplitScreenGuy saw Training flash during a match): with <game>\party_flashshot.txt present, a "no base
// stage" frame in a round asks for a screenshot of the next frame (dumps it to <game>\flashshot_N.png; 16 at most)
volatile LONG g_flashWant = 0;
uint32_t g_clrStage = 0;   // (debug: the game's clear colour in the last stage frame)
int g_flashOn = -1;
// Debug (2026-12-07, TheSplitScreenGuy: the real Training stage - green / blue hologram lines - shows for a frame now and then,
// while every frame is ours): the base stage's texture ids (3D draws in phase 0, which we drop) and the 3D draws a
// rewritten frame KEEPS in a later 3D block with one of those textures. Logged every 10 s as phase / kind / tex /
// vertices x draws; anything but the HUD timer (0x2002+ with C10 / C12) also asks for a flash shot.
uint8_t g_stTex[0x10000 / 8];
struct Leak { uint32_t phase, kind, tex, verts; LONG n; };
Leak g_leak[48];
int g_leakN = 0, g_leakOver = 0;
SRWLOCK g_leakLock = SRWLOCK_INIT;
void NoteLeak(uint32_t phase, uint32_t kind, uint32_t tex, uint32_t verts) {
    AcquireSRWLockExclusive(&g_leakLock);
    int i = 0;
    while (i < g_leakN && !(g_leak[i].phase == phase && g_leak[i].kind == kind && g_leak[i].tex == tex && g_leak[i].verts == verts)) i++;
    if (i < g_leakN) g_leak[i].n++;
    else if (g_leakN < 48) g_leak[g_leakN++] = {phase, kind, tex, verts, 1};
    else g_leakOver++;
    ReleaseSRWLockExclusive(&g_leakLock);
}
Snap g_snap[kSlots];
SRWLOCK g_snapLock = SRWLOCK_INIT;

// ---- command building -------------------------------------------------------------------------------------
constexpr uint32_t kDrawKind = 0x2003;
struct Vtx { float x, y, z, nx, ny, nz, u, v; uint32_t col, pad; };   // 0x28 bytes (the stage's 3D vertex)
// Draw merging (Deck 2026-12-19: Proton's translation thread is the Deck's limit, and its cost goes by the number of
// draws, not their size). A stage draw right after another one with the same picture, nothing in between, joins it:
// one packet, the same triangles in the same order = the same picture. Up to kMergeMax vertices a draw: the lowest
// per-draw cap the later passes have (shadow.cpp's Glacier arch shade reads 1024 vertices of a draw, atmos's arch
// pass 2048). party.ini [debug] noMerge=1 turns it off (A/B).
constexpr uint32_t kMergeMax = 1020;
size_t g_mergeAt = SIZE_MAX;              // where the last stage draw's header starts in the stream being built
const std::vector<uint8_t>* g_mergeVec = nullptr;
volatile LONG g_cntDraws = 0, g_cntMerged = 0;   // stage draws asked for / joined to the one before (10 s log)
bool g_noMerge = plat::DefNoMerge() != 0;
void Cmd(std::vector<uint8_t>& o, int& n, uint32_t kind, const void* data, uint32_t size, uint32_t count, uint32_t tex) {
    if (kind == 0x2003) {
        g_cntDraws++;
        if (!g_noMerge && g_mergeVec == &o && g_mergeAt != SIZE_MAX && g_mergeAt + 0x18 <= o.size()) {
            auto* p = reinterpret_cast<uint32_t*>(o.data() + g_mergeAt);
            // (and the same layer flags in the offset colour's alpha - shadow / move light / occluder; shadow.cpp reads them
            // from a draw's first vertex - and never an occluder: shadow.cpp cuts behind each occluder draw's box)
            const uint32_t fOld = p[6 + 9] >> 24, fNew = count ? reinterpret_cast<const uint32_t*>(data)[9] >> 24 : 0;
            if (g_mergeAt + 0x18 + p[1] == o.size() && p[0] == kind && p[3] == tex && p[4] == 0 && p[5] == 0 && p[2] + count <= kMergeMax &&
                p[1] == p[2] * 0x28 && size == count * 0x28 && fOld == fNew && !(fNew & 0x08)) {
                p[1] += size;
                p[2] += count;
                o.insert(o.end(), reinterpret_cast<const uint8_t*>(data), reinterpret_cast<const uint8_t*>(data) + size);
                g_cntMerged++;
                return;
            }
        }
        g_mergeVec = &o;
        g_mergeAt = o.size();
    } else g_mergeAt = SIZE_MAX;
    // h[4] = the PowerVR list: 1 opaque (the stage: no blending), 0 translucent (ours: alpha)
    uint32_t h[6] = {kind, size, count, tex, 0, 0};
    o.insert(o.end(), reinterpret_cast<uint8_t*>(h), reinterpret_cast<uint8_t*>(h) + sizeof(h));
    o.insert(o.end(), reinterpret_cast<const uint8_t*>(data), reinterpret_cast<const uint8_t*>(data) + size);
    n++;
}
void StateE(std::vector<uint8_t>& o, int& n, uint32_t kind, uint32_t v) { Cmd(o, n, kind, &v, 4, 1, 0); }
// One quad as two triangles: corners TL, BL, TR, BR as seen from the camera (floor: far-left, near-left,
// far-right, near-right); triangles TL TR BL + BR BL TR (the game's winding; the other is culled).
void Quad(std::vector<uint8_t>& o, int& n, const Vtx (&c)[4], uint32_t tex) {
    const Vtx v[6] = {c[0], c[2], c[1], c[3], c[1], c[2]};
    Cmd(o, n, kDrawKind, v, sizeof(v), 6, tex);
}
// Stage haze (TheSplitScreenGuy 2026-12-06): a vertex behind the fighters fades towards the haze colour with its depth - its colour
// x (1 - f), the haze x f added through the offset colour (the game's shaders: rgb = tex x colour + offset; atmos adds
// the special-move light on top). f = amount x an ease-out ramp from z0 (none) to z1 (all of "amount"). Set per frame.
struct HazeNow { float amt = 0.f, z0 = 0.f, z1 = -1.f, r = 0, g = 0, b = 0; } g_haze;
inline float HazeF(float z) {
    if (g_haze.amt <= 0.f || z >= g_haze.z0) return 0.f;
    float t = (g_haze.z0 - z) / std::max(1.f, g_haze.z0 - g_haze.z1);
    t = std::min(1.f, t);
    return g_haze.amt * (1.f - (1.f - t) * (1.f - t));
}
// std::lround for 0 .. 2^23 without the library call (2026-12-25: the haze's six a vertex were half of Titan 3D's stage time);
// the same result for every such value (x - float(i) is exact)
inline uint32_t RoundPos(float x) { const int i = int(x); return uint32_t(i + (x - float(i) >= 0.5f ? 1 : 0)); }
inline uint32_t ScaleRgb(uint32_t c, float k) {
    auto ch = [&](int s) { return RoundPos(float((c >> s) & 255) * k) << s; };
    return (c & 0xFF000000u) | ch(16) | ch(8) | ch(0);
}
inline uint32_t HazeRgb(float f) {
    auto ch = [&](float x) { return RoundPos(std::min(1.f, std::max(0.f, x * f)) * 255.f); };
    return ch(g_haze.r) << 16 | ch(g_haze.g) << 8 | ch(g_haze.b);
}
// the plain way: colour faded, the haze added
inline void HazeVtx(Vtx& v) {
    const float f = HazeF(v.z);
    if (f < 0.004f) return;
    v.col = ScaleRgb(v.col, 1.f - f);
    v.pad = (v.pad & 0xFF000000u) | HazeRgb(f);
}
// Special-move light on layers (TheSplitScreenGuy 2026-12-05): atmos adds the effect lights to stage vertices through their offset
// colour, per vertex. A layer with "fxLight" is drawn as a grid of small quads (one draw) so the light falls off
// across it; every other layer's vertices carry kNoMoveLight in the offset's alpha byte, which atmos skips.
// Fighter shadows (shadow.cpp style 2 receivers): kNoShadow = none on this layer; kShadowFloor = the flat floor's shadow
// seen through it (the picture's ground continues the floor); neither = projected onto it as an upright wall.
void GridQuad(std::vector<uint8_t>& o, int& n, const Vtx (&c)[4], uint32_t tex, int gx, int gy) {
    auto lerp = [&](float s, float t) {   // c: TL, BL, TR, BR; s across, t down
        Vtx v = c[0];
        auto mix = [&](float a, float b, float cc, float d) { return (a * (1 - s) + cc * s) * (1 - t) + (b * (1 - s) + d * s) * t; };
        v.x = mix(c[0].x, c[1].x, c[2].x, c[3].x); v.y = mix(c[0].y, c[1].y, c[2].y, c[3].y); v.z = mix(c[0].z, c[1].z, c[2].z, c[3].z);
        v.u = mix(c[0].u, c[1].u, c[2].u, c[3].u); v.v = mix(c[0].v, c[1].v, c[2].v, c[3].v);
        return v;
    };
    std::vector<Vtx> v;
    v.reserve(size_t(gx) * gy * 6);
    for (int j = 0; j < gy; j++)
        for (int i = 0; i < gx; i++) {
            const float s0 = float(i) / gx, s1 = float(i + 1) / gx, t0 = float(j) / gy, t1 = float(j + 1) / gy;
            const Vtx a = lerp(s0, t0), b = lerp(s0, t1), cc = lerp(s1, t0), d = lerp(s1, t1);
            v.push_back(a); v.push_back(cc); v.push_back(b); v.push_back(d); v.push_back(b); v.push_back(cc);
        }
    Cmd(o, n, kDrawKind, v.data(), uint32_t(v.size() * sizeof(Vtx)), uint32_t(v.size()), tex);
}
void Setup(std::vector<uint8_t>& o, int& n) {
    static const float ident[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    Cmd(o, n, 7, ident, sizeof(ident), 1, 0);
    StateE(o, n, 1, 0x32);      // the select previews' translucent states: alpha blend ...
    StateE(o, n, 2, 0x20000);
    StateE(o, n, 8, 2);
    StateE(o, n, 9, 1);
}
float LayerZ(float depth) { return depth < 0 ? depth * kBackStep : depth * kFrontStep; }

// Milliseconds since the stage was loaded (animation and auto-scroll clock; real time, so it runs on in pauses).
thread_local double t_now = 0;   // > 0: this thread's clock stands here (Rewrite, PublishPlatforms: "boxesMove")
double NowMs() {
    if (t_now > 0) return t_now;
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    if (!g_freq.QuadPart) QueryPerformanceFrequency(&g_freq);
    return double(t.QuadPart - g_t0.QuadPart) * 1000.0 / double(g_freq.QuadPart);
}

// ---- triggers: what the effects do now -------------------------------------------------------------------------
// An effect's strength t ms after its trigger fired: 0 before its delay, easing in, held, easing out, 0 after.
float Env(const FxDef& f, double t) {
    t -= f.delay;
    if (t < 0) return 0.f;
    auto ease = [](double x) { x = std::max(0.0, std::min(1.0, x)); return float(x * x * (3 - 2 * x)); };
    if (t < f.in) return ease(t / f.in);
    t -= f.in;
    if (f.hold < 0 || t < f.hold) return 1.f;
    t -= f.hold;
    if (t < f.out) return 1.f - ease(t / f.out);
    return 0.f;
}
inline uint32_t LerpRgb(uint32_t a, uint32_t b, float e) {
    auto ch = [&](int s) { const float x = float((a >> s) & 255), y = float((b >> s) & 255); return uint32_t(std::lround(x + (y - x) * e)) << s; };
    return ch(16) | ch(8) | ch(0);
}
inline uint32_t MulRgb(uint32_t a, uint32_t b) {   // a x b / 255
    auto ch = [&](int s) { return (((a >> s) & 255) * ((b >> s) & 255) / 255) << s; };
    return ch(16) | ch(8) | ch(0);
}
// The triggers that have fired, oldest first (their effects stack in that order).
struct Fired { int t; double at; };
int FiredNow(const DrawStage& d, Fired* out) {
    int n = 0;
    for (size_t i = 0; i < d.trig.size() && i < size_t(kMaxTrig); i++) {
        const double f = Cell().fire[i];
        if (f >= 0.0) out[n++] = {int(i), f};
    }
    std::sort(out, out + n, [](const Fired& a, const Fired& b) { return a.at < b.at; });
    return n;
}
// Draw thread, once a frame: the stage as the effects have it now.
struct FxFrame {
    bool any = false;
    uint32_t bg = 0, hazeColor = 0; float hazeAmt = 0;
    float gfxRed = 0;                        // the "pools" kit's green mist turned red (a "gfx" effect's "red")
    float gfxAmt = 1;                        // the effects kit (a "gfx" effect fades it; 1 = as the stage sets it)
    float shx = 0, shy = 0;                  // shake offset (world units at the fighters' plane)
    bool sh = false; float shAngle = 0, shHeight = 0, shDark = 1, shFlicker = 0;   // the shadows' light (sh: the stage or an effect sets it)
    uint32_t ftColor = 0xFFFFFF; float ftAmount = 0, ftGlow = 0;                    // the fighters' tint
    float flashA[2] = {}; uint32_t flashC[2] = {}; bool flashAdd[2] = {};   // [0] behind the fighters, [1] in front
    std::vector<int> ovOf;                   // by stage.json layer: index into ov, -1 = as it is
    std::vector<DrawLayer> ov;
    size_t nov = 0;
} g_fxf;
float g_fbRepeatDrop = 0.f;   // "repeatYPerFloor" (opt-in): the stage's floorBreak drop, else 0 (BuildFx -> EmitLayerIn)
void BuildFx(const DrawStage& d) {
    FxFrame& F = g_fxf;
    g_fbRepeatDrop = d.fbOn && d.fbRepeatY ? d.fbDrop : 0.f;
    F.any = false; F.bg = d.bg; F.hazeColor = d.hazeColor; F.hazeAmt = d.hazeAmt; F.shx = F.shy = 0; F.gfxAmt = 1; F.gfxRed = 0;
    F.flashA[0] = F.flashA[1] = 0;
    F.sh = d.shSet; F.shAngle = d.shAngle; F.shHeight = d.shHeight; F.shDark = d.shDark; F.shFlicker = 0;
    F.ftColor = d.ftColor; F.ftAmount = d.ftAmount; F.ftGlow = d.ftGlow;
    const LONG fbFloor = d.fbOn ? Cell().fbFloor : 0;
    const bool fbFall = d.fbOn && Cell().fbFalling;
    const bool drop = fbFloor > 0 || fbFall;
    if (d.trig.empty() && !drop) return;
    Fired fired[kMaxTrig];
    const int nf = d.trig.empty() ? 0 : FiredNow(d, fired);
    if (!nf && !drop) return;
    F.any = true;
    F.ovOf.assign(d.nLayers, -1);
    F.nov = 0;
    auto layerAt = [&](int src) -> DrawLayer* {
        if (src < 0 || size_t(src) >= d.nLayers) return nullptr;
        if (F.ovOf[size_t(src)] >= 0) return &F.ov[size_t(F.ovOf[size_t(src)])];
        const DrawLayer* base = nullptr;
        for (const DrawLayer& L : d.back) if (L.src == src) { base = &L; break; }
        if (!base) for (const DrawLayer& L : d.front) if (L.src == src) { base = &L; break; }
        if (!base) return nullptr;
        if (F.nov >= F.ov.size()) F.ov.resize(F.nov + 1);
        F.ov[F.nov] = *base;
        F.ovOf[size_t(src)] = int(F.nov);
        return &F.ov[F.nov++];
    };
    const double now = NowMs();
    for (int q = 0; q < nf; q++) {
        const TrigDef& t = d.trig[size_t(fired[q].t)];
        const double age = now - fired[q].at;
        for (const FxDef& f : t.fx) {
            const float e = Env(f, age);
            if (f.kind == 0) {
                const bool start = (f.play || f.playFrames || !f.anim.empty()) && age >= f.delay;
                if (e <= 0.f && !start) continue;
                for (int src : f.srcs) {
                    // (pointers into ov stay valid only until the next layerAt: used at once)
                    DrawLayer* L = layerAt(src);
                    if (!L) continue;
                    if (f.play && age >= f.delay) L->t0 = fired[q].at + f.delay;
                    if (f.playFrames && age >= f.delay) L->ft0 = fired[q].at + f.delay;
                    if (L->atLanding && Cell().fireX[fired[q].t] < 1e8f) L->x += Cell().fireX[fired[q].t];   // (ov: a fresh copy of the layer each frame)
                    const AnimDef* sw = nullptr;
                    if (!f.anim.empty() && age >= f.delay && L->anims)   // swap in another animation and start it (item 32)
                        for (const AnimDef& A : *L->anims)
                            if (A.name == f.anim) { sw = &A; L->pose.keys = A.keys; L->pose.loop = A.loop; L->once = A.once; L->t0 = fired[q].at + f.delay; break; }
                    if ((sw || (f.play && age >= f.delay)) && L->mesh) {   // a model: its children follow (their copies of its pose)
                        const double t0 = fired[q].at + f.delay;
                        auto follow = [&](const std::vector<DrawLayer>& from) {
                            for (const DrawLayer& C : from) {
                                if (C.chain.empty()) continue;
                                bool has = false;
                                for (const MPose& p : C.chain) if (p.src == src) { has = true; break; }
                                if (!has) continue;
                                DrawLayer* CL = layerAt(C.src);
                                if (!CL) continue;
                                for (MPose& p : CL->chain) if (p.src == src) {
                                    if (sw) { p.keys = sw->keys; p.loop = sw->loop; p.once = sw->once; }
                                    p.t0 = t0;
                                }
                            }
                        };
                        follow(d.back); follow(d.front);
                        L = layerAt(src);   // (layerAt may have grown the overlay list)
                        if (!L) continue;
                    }
                    if (e <= 0.f) continue;
                    if (f.has & kFOpacity) L->alpha = uint32_t(std::lround(float(L->alpha) + (f.opacity * 255.f - float(L->alpha)) * e));
                    if (f.has & (kFColor | kFBright)) {
                        uint32_t to = f.has & kFColor ? f.color : L->rgb;
                        if (f.has & kFBright) to = ScaleRgb(to, f.bright) & 0xFFFFFF;
                        L->rgb = LerpRgb(L->rgb, to, e);
                    }
                    if (f.has & kFStreak) L->streak += (f.streak - L->streak) * e;
                    if (f.has & (kFScale | kFDx | kFDy)) {
                        const float fs = f.has & kFScale ? 1.f + (f.scale - 1.f) * e : 1.f;
                        const float fx = f.has & kFDx ? f.dx * kUnitsPerTexel * e : 0.f, fy = f.has & kFDy ? f.dy * kUnitsPerTexel * e : 0.f;
                        L->scale *= fs; L->x += fx; L->y += fy;
                        L->pose.fs *= fs; L->pose.fx += fx; L->pose.fy += fy;   // (models and keyframed pictures are placed by their pose)
                        if (L->mesh) {   // its children follow (their copies of its pose)
                            auto follow = [&](const std::vector<DrawLayer>& from) {
                                for (const DrawLayer& C : from) {
                                    bool has = false;
                                    for (const MPose& p : C.chain) if (p.src == src) { has = true; break; }
                                    if (!has) continue;
                                    if (DrawLayer* CL = layerAt(C.src))
                                        for (MPose& p : CL->chain) if (p.src == src) { p.fs *= fs; p.fx += fx; p.fy += fy; }
                                }
                            };
                            follow(d.back); follow(d.front);
                        }
                    }
                }
            } else if (e > 0.f) {
                if (f.kind == 9) {
                    if (f.has & kFAmount) F.gfxAmt += (f.amount - F.gfxAmt) * e;
                    if (f.has & kFGlow) F.gfxRed += (f.glow - F.gfxRed) * e;
                } else if (f.kind == 2) {
                    if (f.has & kFColor) F.hazeColor = LerpRgb(F.hazeColor, f.color, e);
                    if (f.has & kFAmount) F.hazeAmt += (f.amount - F.hazeAmt) * e;
                } else if (f.kind == 3) {
                    if (f.has & kFColor) F.bg = LerpRgb(F.bg, f.color, e);
                } else if (f.kind == 4) {
                    const float a = f.amount * kUnitsPerTexel * e, s = float(age / 1000.0);
                    F.shx += a * 0.5f * (std::sin(s * 47.f) + std::sin(s * 29.3f + 1.f));
                    F.shy += a * 0.5f * (std::sin(s * 41.f + 2.f) + std::sin(s * 23.7f));
                } else if (f.kind == 5) {
                    const int k = f.front ? 1 : 0;
                    const float a = (f.has & kFAmount ? f.amount : 1.f) * e;
                    if (a > F.flashA[k]) { F.flashA[k] = a; F.flashC[k] = f.has & kFColor ? f.color : 0xFFFFFF; F.flashAdd[k] = f.add; }
                } else if (f.kind == 6) {
                    F.sh = true;
                    if (f.has & kFAngle) { float da = std::fmod(f.angle - F.shAngle, 360.f); if (da > 180.f) da -= 360.f; else if (da < -180.f) da += 360.f; F.shAngle += da * e; }   // (the short way round)
                    if (f.has & kFHeight) F.shHeight += (f.height - F.shHeight) * e;
                    if (f.has & kFDark) F.shDark += (f.dark - F.shDark) * e;
                    if (f.has & kFFlicker) F.shFlicker += (f.flicker - F.shFlicker) * e;
                } else if (f.kind == 7) {   // (colour and amount together: a colour change with the amount kept fades in by it)
                    if (f.has & kFColor) F.ftColor = LerpRgb(F.ftColor, f.color, F.ftAmount > 0.f ? e : 1.f);
                    if (f.has & kFAmount) F.ftAmount += (f.amount - F.ftAmount) * e;
                    if (f.has & kFGlow) F.ftGlow += (f.glow - F.ftGlow) * e;
                }
            }
        }
    }
    if (drop) {
        // The breaking floor: every picture layer up by drop x its rate per finished break. While the fighters fall the
        // camera rides yp above its height, which moves a layer by -yp / k on screen (its y in stage units = world y / k):
        // + yp / k holds it still, and the floor's own share of the drop (1 - yp / lift) comes in as they fall, so the
        // next floor arrives under their feet as yp reaches 0 (and at the break nothing jumps: yp = lift).
        const float yp = fbFall ? std::max(0.f, float(Cell().fbYp)) : 0.f, lift = std::max(1.f, float(Cell().fbLiftNow));
        const float part = fbFall ? 1.f - yp / lift : 0.f;
        auto each = [&](const std::vector<DrawLayer>& v) {
            for (const DrawLayer& B : v) {
                if (B.mesh || B.src < 0) continue;
                DrawLayer* L = layerAt(B.src);
                if (!L) continue;
                const float k = (kCamDist - LayerZ(L->depth)) / kCamDist;
                const float dy_ = d.fbDrop * L->dropRate * (float(fbFloor) + part) + (k > 0.05f ? yp / k : 0.f);
                L->y += dy_; L->keyDy += dy_;
            }
        };
        each(d.back); each(d.front);
        if (d.fbModels) {
            // "moveModels" (opt-in, 2026-12-16): models by the same rule, through their pose (stage units, x k when drawn:
            // PoseMat). A model with parents rides its top parent: the drop goes on the top parent's copy in its chain
            // (the chain's rest pose leaves fy out), so a parent and its children move once, together.
            auto rateOf = [&](int src) {
                for (const DrawLayer& R : d.back) if (R.src == src) return R.dropRate;
                for (const DrawLayer& R : d.front) if (R.src == src) return R.dropRate;
                return 1.f;
            };
            auto dyAt = [&](const MPose& p, float rate) {
                const float k = (kCamDist - (LayerZ(p.depth) + p.z)) / kCamDist;
                return d.fbDrop * rate * (float(fbFloor) + part) + (k > 0.05f ? yp / k : 0.f);
            };
            auto models = [&](const std::vector<DrawLayer>& v) {
                for (const DrawLayer& B : v) {
                    if (!B.mesh || B.src < 0) continue;
                    DrawLayer* L = layerAt(B.src);
                    if (!L) continue;
                    if (L->chain.empty()) L->pose.fy += dyAt(L->pose, L->dropRate);
                    else { MPose& top = L->chain.front(); top.fy += dyAt(top, rateOf(top.src)); }
                }
            };
            models(d.back); models(d.front);
        }
        if (fbFall) { F.sh = true; F.shDark = 0.f; }   // (no shadows while they fall: the floor under them is going)
    }
}
// The layer as the effects have it this frame (or itself).
inline const DrawLayer& Eff(const DrawLayer& L) {
    const FxFrame& F = g_fxf;
    if (!F.any || L.src < 0 || size_t(L.src) >= F.ovOf.size() || F.ovOf[size_t(L.src)] < 0) return L;
    return F.ov[size_t(F.ovOf[size_t(L.src)])];
}
float g_shx = 0.f, g_shy = 0.f;   // this frame's shake (EmitLayerIn)
// A flash: one quad over the whole view, at z (just behind the fighters, or in front of them).
void EmitFlash(std::vector<uint8_t>& o, int& n, const DrawStage& d, int k, float p00) {
    const FxFrame& F = g_fxf;
    if (!F.any || F.flashA[k] < 0.004f || !d.whiteTex) return;
    const float z = k ? 300.f : -20.f, dist = kCamDist - z;
    const float hw = 1600.f + 1.6f * dist / std::max(0.2f, p00), lo = -2000.f, hi = 4000.f;
    const uint32_t col = uint32_t(std::lround(std::min(1.f, F.flashA[k]) * 255.f)) << 24 | F.flashC[k];
    Vtx c[4] = {{-hw, hi, z, 0, 0, 1, d.wu, d.wv, col, kNoMoveLight | kNoShadow}, {-hw, lo, z, 0, 0, 1, d.wu, d.wv, col, kNoMoveLight | kNoShadow},
                {hw, hi, z, 0, 0, 1, d.wu, d.wv, col, kNoMoveLight | kNoShadow}, {hw, lo, z, 0, 0, 1, d.wu, d.wv, col, kNoMoveLight | kNoShadow}};
    if (F.flashAdd[k]) StateE(o, n, 1, 0x12);
    Quad(o, n, c, d.whiteTex);
    if (F.flashAdd[k]) StateE(o, n, 1, 0x32);
}

// Danger Room hologram (item 26): while the room switches stages, a dark-blue veil, a cyan grid and a scan band
// sweeping up, behind the fighters (z -20, like the flash). g_holoAmt = 0..1000 (game thread), g_holoMs = its clock.
volatile LONG g_holoAmt = 0, g_holoMs = 0;
void EmitHolo(std::vector<uint8_t>& o, int& n, const DrawStage& d, float p00) {
    const float a = float(g_holoAmt) / 1000.f;
    if (a < 0.004f || !d.whiteTex) return;
    const float z = -20.f, dist = kCamDist - z;
    const float hw = 1600.f + 1.6f * dist / std::max(0.2f, p00), lo = -400.f, hi = 1800.f;
    auto quad = [&](float x0, float y0, float x1, float y1, uint32_t col) {
        Vtx c[4] = {{x0, y1, z, 0, 0, 1, d.wu, d.wv, col, kNoMoveLight | kNoShadow}, {x0, y0, z, 0, 0, 1, d.wu, d.wv, col, kNoMoveLight | kNoShadow},
                    {x1, y1, z, 0, 0, 1, d.wu, d.wv, col, kNoMoveLight | kNoShadow}, {x1, y0, z, 0, 0, 1, d.wu, d.wv, col, kNoMoveLight | kNoShadow}};
        Quad(o, n, c, d.whiteTex);
    };
    auto argb = [](float al, uint32_t rgb) { return uint32_t(std::lround(std::min(1.f, std::max(0.f, al)) * 255.f)) << 24 | rgb; };
    quad(-hw, lo, hw, hi, argb(a * 0.88f, 0x06101C));   // veil
    StateE(o, n, 1, 0x12);                                 // additive
    // Parallax (TheSplitScreenGuy 2026-12-10, "more layers of hologram lines"): grids at other depths, far ones first. Being at
    // their own z in the stage's 3D space, the camera moves each at its own speed; each also drifts slowly.
    struct HL { float z, step, th, al, drift; uint32_t rgb; };
    static const HL kLayers[3] = {{-1500.f, 170.f, 5.f, 0.30f, 14.f, 0x1848E0},
                                  {-650.f, 128.f, 4.f, 0.40f, -22.f, 0x2C8CFF},
                                  {140.f, 230.f, 2.f, 0.22f, 36.f, 0x90F0FF}};
    const float tsec = float(g_holoMs) / 1000.f;
    for (const HL& L : kLayers) {
        const float ld = kCamDist - L.z, k = ld / dist;
        const float lhw = 1600.f + 1.6f * ld / std::max(0.2f, p00), llo = lo * k, lhi = hi * k;
        const float off = std::fmod(tsec * L.drift, L.step);
        const float la = a * L.al * (0.75f + 0.25f * std::sin(tsec * 3.1f + L.z));
        auto q = [&](float x0, float y0, float x1, float y1, uint32_t col) {
            Vtx c[4] = {{x0, y1, L.z, 0, 0, 1, d.wu, d.wv, col, kNoMoveLight | kNoShadow}, {x0, y0, L.z, 0, 0, 1, d.wu, d.wv, col, kNoMoveLight | kNoShadow},
                        {x1, y1, L.z, 0, 0, 1, d.wu, d.wv, col, kNoMoveLight | kNoShadow}, {x1, y0, L.z, 0, 0, 1, d.wu, d.wv, col, kNoMoveLight | kNoShadow}};
            Quad(o, n, c, d.whiteTex);
        };
        for (float x = -std::floor(lhw / L.step) * L.step + off; x <= lhw; x += L.step) q(x - L.th, llo, x + L.th, lhi, argb(la, L.rgb));
        for (float y = std::floor(llo / L.step) * L.step - off; y <= lhi; y += L.step) q(-lhw, y - L.th, lhw, y + L.th, argb(la * (y < 0.f ? 0.7f : 1.f), L.rgb));
    }
    const float step = 96.f, th = 3.f;
    const float ga = a * (0.55f + 0.15f * std::sin(float(g_holoMs) * 0.02f));
    for (float x = -std::floor(hw / step) * step; x <= hw; x += step) quad(x - th, lo, x + th, hi, argb(ga, 0x30C8FF));
    for (float y = 0.f; y <= hi; y += step) quad(-hw, y - th, hw, y + th, argb(ga, 0x30C8FF));
    for (float y = -step; y >= lo; y -= step) quad(-hw, y - th, hw, y + th, argb(ga * 0.7f, 0x30C8FF));
    const float sy = lo + (hi - lo) * float(g_holoMs % 1400) / 1400.f;   // scan band
    quad(-hw, sy - 60.f, hw, sy, argb(a * 0.18f, 0x60E0FF));
    quad(-hw, sy - 6.f, hw, sy + 6.f, argb(a * 0.8f, 0xA0F4FF));
    StateE(o, n, 1, 0x32);
}

// The Danger Room's hologram floor over a new stage's gaps (2026-12-27): glowing tiles at the floor's height; it goes from blue to red
// (TheSplitScreenGuy 2026-12-27) and blinks faster and faster in its last 1.3 s. Set by the game thread every frame (party.cpp PartyHoloApply).
struct HoloFloor { float y = 0.f, left = 0.f, span[2 * 32] = {}; volatile LONG n = 0; } g_hf;
void EmitHoloFloor(std::vector<uint8_t>& o, int& n, const DrawStage& d) {
    const int ns = int(g_hf.n);
    const float left = g_hf.left, y = g_hf.y + 0.5f;
    if (ns <= 0 || left <= 0.f || !d.whiteTex) return;
    const float t = float(std::fmod(NowMs(), 600000.0)) / 1000.f, end = left < 1300.f ? 1.f - left / 1300.f : 0.f;   // end: 0..1 while it goes out
    float a = 0.85f + 0.15f * std::sin(t * 23.f) * std::sin(t * 7.3f);
    if (std::fmod(t * 1.7f, 1.f) < 0.05f) a *= 0.45f;   // (a drop-out now and then)
    if (end > 0.f) a *= std::sin(6.2832f * (3.f * end + 5.f * end * end)) > -0.25f ? 1.f - 0.25f * end : 0.12f;
    float hue = std::min(1.f, std::max(0.f, (2900.f - left) / 1900.f));   // blue, over purple, all red for the last second
    hue = hue * hue * (3.f - 2.f * hue);
    auto mix = [&](int from, int to) { return uint32_t(float(from) + float(to - from) * hue); };
    const uint32_t fill = mix(0x10, 0xF0) << 16 | mix(0x90, 0x10) << 8 | mix(0xF0, 0x18), line = mix(0xB0, 0xFF) << 16 | mix(0xF8, 0xB0) << 8 | mix(0xFF, 0xA0);
    auto argb = [&](float al, uint32_t rgb) { return uint32_t(std::lround(std::min(1.f, std::max(0.f, al * a)) * 255.f)) << 24 | rgb; };
    const uint32_t pad = kNoMoveLight | kNoShadow;
    auto flat = [&](float x0, float z0, float x1, float z1, uint32_t col) {   // (lying: far-left, near-left, far-right, near-right)
        Vtx c[4] = {{x0, y, z0, 0, 0, 1, d.wu, d.wv, col, pad}, {x0, y, z1, 0, 0, 1, d.wu, d.wv, col, pad}, {x1, y, z0, 0, 0, 1, d.wu, d.wv, col, pad}, {x1, y, z1, 0, 0, 1, d.wu, d.wv, col, pad}};
        Quad(o, n, c, d.whiteTex);
    };
    const float zf = -240.f, zn = 120.f;
    for (int i = 0; i < ns && i < 32; i++) {
        const float x0 = g_hf.span[2 * i], x1 = g_hf.span[2 * i + 1];
        if (x1 - x0 < 4.f) continue;
        flat(x0, zf, x1, zn, argb(0.72f, fill));
        for (float x = std::ceil(x0 / 60.f) * 60.f; x <= x1; x += 60.f) flat(x - 2.f, zf, x + 2.f, zn, argb(0.9f, line));
        for (float z = zf; z <= zn; z += 60.f) flat(x0, z - 5.f, x1, z + 5.f, argb(0.9f, line));
        auto wall = [&](float lo, float hi, float z, uint32_t col) {   // the front edge, the light under it, the glow over it (behind the heroes)
            Vtx c[4] = {{x0, hi, z, 0, 0, 1, d.wu, d.wv, col, pad}, {x0, lo, z, 0, 0, 1, d.wu, d.wv, col, pad}, {x1, hi, z, 0, 0, 1, d.wu, d.wv, col, pad}, {x1, lo, z, 0, 0, 1, d.wu, d.wv, col, pad}};
            Quad(o, n, c, d.whiteTex);
        };
        wall(y - 7.f, y, zn, argb(1.f, line));
        wall(y - 20.f, y - 7.f, zn, argb(0.6f, fill));
        wall(y - 40.f, y - 20.f, zn, argb(0.28f, fill));
        StateE(o, n, 1, 0x12);
        for (int k = 0; k < 5; k++) wall(y, y + 24.f * float(k + 1), zf, argb(0.10f, fill));
        StateE(o, n, 1, 0x32);
    }
}

// ---- auto normal maps: the frame's lights (draw thread) -------------------------------------------------------
// type 0 = key (x, y = the sideways direction towards it), 1 = point (x, y, z stage position, reach rad); rgb x strength.
struct NLight { int type; float x, y, z, rad, r, g, b; };
std::vector<NLight> g_nl;
std::vector<KeyDir> g_mKeys;   // models: this frame's key lights, ambient, point lights (FrameLights)
float g_mAmb[3] = {0.45f, 0.45f, 0.45f};
std::vector<NLight> g_mPts;
// per frame, all models: the game's frame has room for only so much (model-test 2026-12-06: ~25 000 model vertices
// drew, ~39 000 gave the grey screen with no fighters, as Titan's relief passes did) - ~7 300 triangles
constexpr int kModelVerts = 22000;
int g_mVtxLeft = 0, g_mVtxMax = 0;
// The stage camera this frame (RewriteInner): models drop the triangles that face away from it or are off screen
// before they count against the budget (2026-12-15: Brasshaven's train body was left out - its tiled roof alone took
// 52 000 vertices, most of them facing away; a two-sided model now costs one side). party.ini [debug] noModelCull=1 = off.
struct ModelCam { bool on = false; float eye[3] = {}, m[16] = {}; } g_mcam;
void SetModelCam(const float* cam) {   // cam = projection, view (row vectors: clip = p * V * P)
    static ULONGLONG readAt = 0;
    static bool off = false;
    if (GetTickCount64() - readAt > 1000) {
        readAt = GetTickCount64();
        off = !input::IniPath().empty() && GetPrivateProfileIntW(L"debug", L"noModelCull", 0, input::IniPath().c_str()) != 0;
    }
    const float *P = cam, *V = cam + 16;
    ModelCam& c = g_mcam;
    for (int r = 0; r < 4; r++) for (int q = 0; q < 4; q++)
        c.m[r * 4 + q] = V[r * 4] * P[q] + V[r * 4 + 1] * P[4 + q] + V[r * 4 + 2] * P[8 + q] + V[r * 4 + 3] * P[12 + q];
    for (int q = 0; q < 3; q++) c.eye[q] = -(V[12] * V[q * 4] + V[13] * V[q * 4 + 1] + V[14] * V[q * 4 + 2]);
    c.on = !off && std::fabs(c.eye[2] - kCamDist) < 80.f;   // (the match camera stands kCamDist in front; anything else: no culling)
}
// Per-frame budget for the relief passes (Titan with relief on 11 layers, 3 of them repeated: ~140 passes, ~3 MB a
// frame, and the game drew a grey screen with no fighters): at most kNormDraws passes / kNormVerts vertices a frame.
constexpr int kNormDraws = 96, kNormVerts = 20000;   // (passes are batched per layer: <= 8 a layer)
int g_nDrawLeft = 0, g_nVtxLeft = 0;
// A point on a layer's first copy (ax / ay: fighters' pixels from the picture's centre, y up) in stage space, with
// the layer's bob / scroll / turn now (as EmitLayer). A scrolling layer's copy wraps, so the point jumps back then.
// ---- model poses: keyframes + parents (MKey) ----
// x, y, z, yaw, pitch, roll, scale at time t (seconds) from the keys (or the layer's own values without keys)
void SampleKeys(const MPose& p, double t, float o[9]) {   // [7], [8]: the picture's slide so far ("slideU" / "slideV", repeats)
    o[0] = p.x; o[1] = p.y; o[2] = p.z; o[3] = p.yaw; o[4] = p.pitch; o[5] = p.roll; o[6] = p.scale; o[7] = o[8] = 0.f;
    const size_t n = p.keys.size();
    if (!n) return;
    auto put = [&](const MKey& k) { o[0] = k.x; o[1] = k.y; o[2] = k.z; o[3] = k.yaw; o[4] = k.pitch; o[5] = k.roll; o[6] = k.scale; o[7] = k.u; o[8] = k.v; };
    const float first = p.keys.front().t, last = p.keys.back().t;
    const bool wrap = p.loop > last + 1e-3f;
    const double len = wrap ? p.loop : last;
    if (n == 1 || len <= 1e-4) { put(p.keys.front()); return; }
    const double tt = std::fmod(std::max(0.0, t), len);
    const MKey *a = nullptr, *b = nullptr;
    double ta = 0, tb = 1;
    if (tt < first) {
        if (!wrap) { put(p.keys.front()); return; }
        a = &p.keys.back(); b = &p.keys.front(); ta = double(last) - len; tb = first;
    } else if (tt >= last) {
        if (!wrap) { put(p.keys.back()); return; }
        a = &p.keys.back(); b = &p.keys.front(); ta = last; tb = len + first;
    } else {
        // (binary search: a recorded mover has thousands of keys; first <= tt < last here, so 1 <= hi < n)
        const size_t hi = size_t(std::upper_bound(p.keys.begin(), p.keys.end(), tt, [](double v, const MKey& k) { return v < double(k.t); }) - p.keys.begin());
        if (hi == 0 || hi >= n) { put(p.keys.back()); return; }
        a = &p.keys[hi - 1]; b = &p.keys[hi]; ta = a->t; tb = b->t;
    }
    double f = tb - ta > 1e-6 ? (tt - ta) / (tb - ta) : 1.0;
    f = std::max(0.0, std::min(1.0, f));
    if (a->ease == 2) f = 0;                    // hold
    else if (a->ease == 0) f = f * f * (3 - 2 * f);   // smooth
    const float fa[9] = {a->x, a->y, a->z, a->yaw, a->pitch, a->roll, a->scale, a->u, a->v}, fb[9] = {b->x, b->y, b->z, b->yaw, b->pitch, b->roll, b->scale, b->u, b->v};
    for (int q = 0; q < 9; q++) o[q] = float(fa[q] + (fb[q] - fa[q]) * f);
}
struct M34 { float a[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}; };   // rows of [3 x 3 | translation]
M34 MulM(const M34& A, const M34& B) {
    M34 C;
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) C.a[r * 4 + c] = A.a[r * 4] * B.a[c] + A.a[r * 4 + 1] * B.a[4 + c] + A.a[r * 4 + 2] * B.a[8 + c];
        C.a[r * 4 + 3] = A.a[r * 4] * B.a[3] + A.a[r * 4 + 1] * B.a[7] + A.a[r * 4 + 2] * B.a[11] + A.a[r * 4 + 3];
    }
    return C;
}
M34 InvM(const M34& A) {
    const float* m = A.a;
    const float c00 = m[5] * m[10] - m[6] * m[9], c01 = m[6] * m[8] - m[4] * m[10], c02 = m[4] * m[9] - m[5] * m[8];
    const float det = m[0] * c00 + m[1] * c01 + m[2] * c02;
    M34 R;
    if (std::fabs(det) < 1e-12f) return R;
    const float id = 1.f / det;
    float* r = R.a;
    r[0] = c00 * id; r[1] = (m[2] * m[9] - m[1] * m[10]) * id; r[2] = (m[1] * m[6] - m[2] * m[5]) * id;
    r[4] = c01 * id; r[5] = (m[0] * m[10] - m[2] * m[8]) * id; r[6] = (m[2] * m[4] - m[0] * m[6]) * id;
    r[8] = c02 * id; r[9] = (m[1] * m[8] - m[0] * m[9]) * id; r[10] = (m[0] * m[5] - m[1] * m[4]) * id;
    for (int q = 0; q < 3; q++) r[q * 4 + 3] = -(r[q * 4] * m[3] + r[q * 4 + 1] * m[7] + r[q * 4 + 2] * m[11]);
    return R;
}
// a layer's own placement at time t (rest: time 0, no spin / bob = where it was placed)
M34 PoseMat(const MPose& p, double t, bool rest) {
    float v[9];
    if (rest && p.hasRest) { const MKey& r = p.rest; v[0] = r.x; v[1] = r.y; v[2] = r.z; v[3] = r.yaw; v[4] = r.pitch; v[5] = r.roll; v[6] = r.scale; }
    else SampleKeys(p, rest ? 0.0 : t, v);
    if (!rest) { v[0] += p.fx; v[1] += p.fy; v[6] *= p.fs; }
    float yaw = v[3], pitch = v[4], roll = v[5], by = 0;
    if (!rest) {
        yaw += float(std::fmod(double(p.spinY) * t, 360.0)); pitch += float(std::fmod(double(p.spinX) * t, 360.0)); roll += float(std::fmod(double(p.spinZ) * t, 360.0));
        if (p.bob != 0.f) by = float(p.bob * kUnitsPerTexel * std::sin(6.283185307179586 * (t / p.bobT + p.bobPhase)));
        if (p.clock) {   // MvC2 Clock Tower (FUN_14064dbd0): minute hand minutes x 6 deg, hour hand (h % 12 x 60 + min) / 2
            SYSTEMTIME st; GetLocalTime(&st);
            pitch += p.clock == 1 ? float(st.wMinute * 6) : float(((st.wHour % 12) * 60 + st.wMinute) / 2);
        }
    }
    const float zc = LayerZ(p.depth) + v[2], k = p.world ? 1.f : (kCamDist - zc) / kCamDist, s = v[6] * k;
    float R[9];
    RotMat(yaw, pitch, roll, R);
    M34 M;
    for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) M.a[r * 4 + c] = R[r * 3 + c] * s;
    M.a[3] = v[0] * k; M.a[7] = (v[1] + by) * k; M.a[11] = zc;
    return M;
}
// When a layer's animation starts (NowMs): a trigger's "play" (t0); else a "once" layer starts with the fight
// (TheSplitScreenGuy 2026-12-09: the giant Sentinel's rise was over before the intro ended - the stage loads before it) and holds
// its first pose until then; else the stage's load (0).
// (Cell().fightMs: NowMs at this match's fight start, -1 = not started; RunTriggers)
double AnimStart(const DrawLayer& L) {
    if (L.t0 > 0) return L.t0;
    if (!L.once) return 0;
    const double f = Cell().fightMs;
    return f >= 0 ? f : NowMs();
}
// A layer's bob (x "bob"): a sine on the stage clock; with "bobFrom" (s after its animation's start; TheSplitScreenGuy 2026-12-13,
// COTA Ice on the Beach: the beach only bobs once the ride has started) from rest, up and back down (1 - cos), the
// shape of the arcade's (a velocity triangle wave, 0x7176A).
double BobAt(const DrawLayer& L, double now) {
    if (L.bobFrom <= 0.f) return std::sin(6.283185307179586 * (now / 1000.0 / L.bobT + L.bobPhase));
    const double s = (now - AnimStart(L)) / 1000.0 - L.bobFrom;
    return s <= 0 ? 0.0 : 1.0 - std::cos(6.283185307179586 * s / L.bobT);
}// a model's animation time (s): the stage clock, or with "once" (2026-12-07: Rimeforge's flying shards) the time since a
// trigger's "play" (t0; 0 = the stage's start), held at its last key
double ModelTime(const DrawLayer& L) {
    if (!L.once) return (L.t0 > 0 ? NowMs() - L.t0 : NowMs()) / 1000.0;   // (a trigger restarted / swapped its animation: from then)
    const double t = std::max(0.0, NowMs() - AnimStart(L)) / 1000.0, last = L.pose.keys.empty() ? 0.0 : double(L.pose.keys.back().t);
    return std::min(t, last - 1e-4);   // (just short of the last key: SampleKeys wraps time at the last key back to 0)
}
// model units -> world now: the parents' motion (each one's pose now x its pose at rest, inverted), then its own
M34 ModelWorld(const DrawLayer& L, double t) {
    M34 W;
    for (const MPose& p : L.chain) {
        double tp = t;   // a parent a trigger restarted / swapped: on its own clock (item 32)
        if (p.t0 > 0) {
            tp = std::max(0.0, NowMs() - p.t0) / 1000.0;
            if (p.once && !p.keys.empty()) tp = std::min(tp, double(p.keys.back().t) - 1e-4);
        }
        W = MulM(W, MulM(PoseMat(p, tp, false), InvM(PoseMat(p, t, true))));
    }
    return MulM(W, PoseMat(L.pose, t, false));
}

void LayerPoint(const DrawLayer& L, float ax, float ay, float* wx, float* wy, float* wz) {
    if (L.mesh) {   // a model: its pivot now (keys, spins, parents) + the offset at the fighters' scale
        const M34 M = ModelWorld(L, ModelTime(L));
        const float k = (kCamDist - M.a[11]) / kCamDist;
        *wx = M.a[3] + ax * kUnitsPerTexel * k; *wy = M.a[7] + ay * kUnitsPerTexel * k; *wz = M.a[11];
        return;
    }
    const float z = LayerZ(L.depth), k = (kCamDist - z) / kCamDist;
    const float upt = kUnitsPerTexel * L.scale * k, w = L.wTex * upt * L.sx, h = L.hTex * upt * L.sy;
    const double now = NowMs();
    const float pitch = w + L.gapX * upt * L.sx;
    float ox = 0, oy = 0;
    if (L.scrollX != 0.f && w > 1.f) ox = float(std::fmod(L.scrollX * kUnitsPerTexel * k * now / 1000.0, double(pitch)));
    if (L.scrollY != 0.f && h > 1.f) oy = float(std::fmod(L.scrollY * kUnitsPerTexel * k * now / 1000.0, double(h)));
    if (L.bob != 0.f) oy += float(L.bob * kUnitsPerTexel * k * BobAt(L, now));
    if (L.repShiftX != 0.f && L.repeat && w > 1.f) ox = float(std::fmod(double(ox) + double(L.repShiftX) * upt * L.sx, double(pitch)));   // (as EmitLayerIn)
    const double deg = L.angle + (L.spin != 0.f ? std::fmod(double(L.spin) * now / 1000.0, 360.0) : 0.0);
    const float ca = float(std::cos(deg * 0.017453292519943295)), sa = float(std::sin(deg * 0.017453292519943295));
    const float mx = L.x * k + ox, my = L.y * k + oy + h * 0.5f;
    const float dx = ax * upt * L.sx * (L.flipX ? -1.f : 1.f), dy = ay * upt * L.sy * (L.flipY ? -1.f : 1.f);
    *wx = mx + dx * ca - dy * sa; *wy = my + dx * sa + dy * ca; *wz = z;
}
void FrameLights(const DrawStage& d) {
    const int stage = d.base;
    g_nl.clear();
    {   // the caps were sized for the game's 2 MB vertex arena (1450 KB of frame data); simul::GrowArena raises it
        // (2026-12-08, decoded Swamp in Hero Clash lost an 816-vertex model to the 22 000 cap at 1.2 MB frames)
        const double grow = std::max(1.0, double(simul::FrameBudget()) / (1450.0 * 1024.0));
        g_nDrawLeft = kNormDraws; g_nVtxLeft = int(kNormVerts * grow); g_mVtxLeft = g_mVtxMax = int(kModelVerts * grow);
    }
    const float t = float(NowMs() / 1000.0);
    // lights following a layer: moved for the fighters (stagelight override: the point on screen at the fighters'
    // scale) and for the relief (the point itself, just in front of its layer)
    struct At { int light; float x, y, z; };
    At at[stagelight::kMaxLights + 1]; int nat = 0;
    for (const DrawStage::DrawAnchor& a : d.anchors) {
        const std::vector<DrawLayer>& v = a.front ? d.front : d.back;
        if (a.layer >= v.size() || nat >= stagelight::kMaxLights + 1) continue;
        float x, y, z;
        LayerPoint(v[a.layer], a.ax, a.ay, &x, &y, &z);
        const float k = (kCamDist - z) / kCamDist;
        stagelight::SetOverridePos(stage, a.light, x / k, y / k);
        static DWORD lastLog = 0;
        if (GetTickCount() - lastLog > 10000) { lastLog = GetTickCount(); Logf("customstage: light %d follows its layer: stage %.0f, %.0f (relief at %.0f, %.0f, %.0f)", a.light + 1, x / k, y / k, x, y, z + 40.f); }
        at[nat++] = {a.light, x, y, z + 40.f};
    }
    int li = -1;
    for (const stagelight::Light& l : stagelight::Get(stage)) {
        li++;
        float a = 1.f;   // (as shaderfx AnimFactor)
        if (l.anim == stagelight::kPulse) a = 0.75f + 0.25f * std::sin(t * 3.f * l.speed + l.phase);
        else if (l.anim == stagelight::kFlicker) a = 0.8f + 0.2f * (0.5f + 0.5f * (0.55f * std::sin(t * 6.3f * l.speed + l.phase) + 0.3f * std::sin(t * 11.7f * l.speed + 1.3f + l.phase)));
        else if (l.anim == stagelight::kBlink) a = std::sin(t * 3.f * l.speed + l.phase) > 0.f ? 1.f : 0.15f;
        const float k = l.intensity * a;
        if (l.type == stagelight::kKey) {
            const float dx = l.x, dy = -l.y, len = std::sqrt(dx * dx + dy * dy);   // (screen y is down)
            if (len < 1e-3f) continue;
            const float side = len / std::sqrt(len * len + l.depth * l.depth);   // (from straight in front: no relief)
            g_nl.push_back({0, dx / len, dy / len, 0.f, 0.f, l.r * k * side, l.g * k * side, l.b * k * side});
        } else if (l.type == stagelight::kPoint) {
            const float x = l.x + (l.anim == stagelight::kSweep ? l.swing * std::sin(t * l.speed + l.phase) : 0.f);
            const At* an = nullptr;
            for (int q = 0; q < nat; q++) if (at[q].light == li) an = &at[q];
            if (an) g_nl.push_back({1, an->x, an->y, an->z, std::max(1.f, l.radius), l.r * k, l.g * k, l.b * k});
            else g_nl.push_back({1, x, l.y, l.depth * kBackStep, std::max(1.f, l.radius), l.r * k, l.g * k, l.b * k});
        }
    }
    {   // models (EmitModel): key directions, ambient, point lights in the world
        const std::vector<stagelight::Light> ls = stagelight::Get(stage);
        KeyLights(ls, &g_mKeys, g_mAmb);
        g_mPts.clear();
        for (const NLight& n : g_nl) if (n.type == 1 && (n.r != 0.f || n.g != 0.f || n.b != 0.f)) g_mPts.push_back(n);   // (a trigger's light waiting adds nothing)
    }
    atmos::MoveLightWorld ml[6];
    const int nm = atmos::MoveLightsWorld(ml, 6);
    for (int i = 0; i < nm; i++)
        g_nl.push_back({1, ml[i].x, ml[i].y, ml[i].z, std::max(1.f, ml[i].rad), ml[i].r * 1.4f, ml[i].g * 1.4f, ml[i].b * 1.4f});
}
// The relief passes over one copy of a "normals" layer (corners c: TL, BL, TR, BR, uvs in the layer's own picture;
// ca / sa = its rotation): per grid vertex the lights' sideways direction in the picture's frame; additive passes
// (state 1 = 0x12) light the slopes facing a light, alpha passes in black (0x32) shade the slopes facing away
// from the key lights.
// The triangles go into acc (4 shade passes, then 4 light passes) for the whole layer: FlushNormals draws each pass
// once for all its copies (a repeated layer: 8 draws, not 8 per copy).
void EmitNormals(const DrawLayer& L, const Vtx (&c)[4], float ca, float sa, int copies, std::vector<Vtx> (&acc)[8]) {
    if (g_nl.empty() || g_nVtxLeft < 6) return;
    const float kLit = 0.6f * L.normalStr, kShade = 0.45f * L.normalStr;
    // The lights that reach this copy (2026-12-06, TheSplitScreenGuy: "an option to limit the amount of lights"): a point light
    // whose radius misses the copy's box is dropped; with "normalLights" N > 0 only the N strongest stay (strength at
    // the box's nearest point). Only key (directional) lights left -> the same light at every vertex: one cell, not a
    // grid of up to 100 (most of Ashen Crown's relief sprites were drawn as full grids for nothing).
    const NLight* use[24]; float wt[24]; int nuse = 0;
    {
        float bx0 = c[0].x, bx1 = c[0].x, by0 = c[0].y, by1 = c[0].y, bz = (c[0].z + c[3].z) * 0.5f;
        for (int q = 1; q < 4; q++) { bx0 = std::min(bx0, c[q].x); bx1 = std::max(bx1, c[q].x); by0 = std::min(by0, c[q].y); by1 = std::max(by1, c[q].y); }
        for (const NLight& l : g_nl) {
            if (nuse >= 24) break;
            const float lum = std::max(l.r, std::max(l.g, l.b));
            float w = lum;
            if (l.type != 0) {
                const float dx = l.x < bx0 ? bx0 - l.x : l.x > bx1 ? l.x - bx1 : 0.f, dy = l.y < by0 ? by0 - l.y : l.y > by1 ? l.y - by1 : 0.f, dz = l.z - bz;
                const float d = std::sqrt(dx * dx + dy * dy + dz * dz * 0.2f);
                if (d >= l.rad) continue;
                const float f = 1.f - d / l.rad;
                w = lum * f * f;
            }
            if (w <= 0.f) continue;
            use[nuse] = &l; wt[nuse] = w; nuse++;
        }
        if (L.normalLights > 0 && nuse > L.normalLights) {   // the strongest first (n <= 24: a simple selection)
            for (int a = 0; a < L.normalLights; a++)
                for (int b = a + 1; b < nuse; b++)
                    if (wt[b] > wt[a]) { std::swap(wt[a], wt[b]); std::swap(use[a], use[b]); }
            nuse = L.normalLights;
        }
    }
    if (!nuse) return;
    bool anyPoint = false;
    for (int q = 0; q < nuse; q++) anyPoint |= use[q]->type != 0;
    auto len = [](const Vtx& a, const Vtx& b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y)); };
    int gx = anyPoint ? std::max(1, std::min(10, int(std::ceil(len(c[0], c[2]) / 180.f)))) : 1;
    int gy = anyPoint ? std::max(1, std::min(10, int(std::ceil(len(c[0], c[1]) / 180.f)))) : 1;
    const int cellCap = std::max(1, 100 / std::max(1, copies));   // a repeated layer: coarser cells per copy
    while (gx * gy > cellCap) { if (gx >= gy) gx = std::max(1, gx - 1); else gy = std::max(1, gy - 1); if (gx == 1 && gy == 1) break; }
    const int nv = (gx + 1) * (gy + 1);
    Vtx P[121];
    float A[4][121][3] = {}, D[4][121] = {};
    for (int j = 0; j <= gy; j++)
        for (int i = 0; i <= gx; i++) {
            const float s = float(i) / gx, tt = float(j) / gy;
            auto mix = [&](float a, float b, float cc, float d) { return (a * (1 - s) + cc * s) * (1 - tt) + (b * (1 - s) + d * s) * tt; };
            Vtx v = c[0];
            v.x = mix(c[0].x, c[1].x, c[2].x, c[3].x); v.y = mix(c[0].y, c[1].y, c[2].y, c[3].y); v.z = mix(c[0].z, c[1].z, c[2].z, c[3].z);
            v.u = mix(c[0].u, c[1].u, c[2].u, c[3].u); v.v = mix(c[0].v, c[1].v, c[2].v, c[3].v);
            v.pad = kNoMoveLight | kNoShadow;
            P[j * (gx + 1) + i] = v;
        }
    auto add = [&](int vi, float ix, float iy, float r, float g, float b, float shade) {
        if (L.flipX) ix = -ix;   // (a mirrored picture's slopes face the other way)
        if (L.flipY) iy = -iy;
        const float comp[4] = {std::max(0.f, ix), std::max(0.f, -ix), std::max(0.f, iy), std::max(0.f, -iy)};
        static const int opp[4] = {1, 0, 3, 2};
        for (int p = 0; p < 4; p++) {
            if (comp[p] <= 0.f) continue;
            A[p][vi][0] += r * comp[p]; A[p][vi][1] += g * comp[p]; A[p][vi][2] += b * comp[p];
            D[opp[p]][vi] += shade * comp[p];
        }
    };
    for (int ui = 0; ui < nuse; ui++) {
        const NLight& l = *use[ui];
        if (l.type == 0) {   // the same for every vertex
            const float ix = l.x * ca + l.y * sa, iy = -l.x * sa + l.y * ca;
            const float lum = std::max(l.r, std::max(l.g, l.b));
            for (int vi = 0; vi < nv; vi++) add(vi, ix, iy, l.r, l.g, l.b, lum);
            continue;
        }
        for (int vi = 0; vi < nv; vi++) {
            const float dx = l.x - P[vi].x, dy = l.y - P[vi].y, dz = l.z - P[vi].z;
            const float d = std::sqrt(dx * dx + dy * dy + dz * dz * 0.2f);
            if (d >= l.rad) continue;
            float f = 1.f - d / l.rad; f *= f;
            const float lat = std::sqrt(dx * dx + dy * dy);
            if (lat < 1e-3f) continue;
            const float share = lat / std::sqrt(lat * lat + dz * dz * 0.2f + 900.f);   // (a light just in front: little relief)
            const float ux = dx / lat * share * f, uy = dy / lat * share * f;
            add(vi, ux * ca + uy * sa, -ux * sa + uy * ca, l.r, l.g, l.b, 0.f);
        }
    }
    // (2026-12-06, Ashen Crown perf: each grid vertex was built once per cell corner - up to 6 times - per pass; now
    // once per pass into Q, the cells copy them. Haze depends only on z: once per vertex for all 8 passes.)
    float hz[121];
    for (int vi = 0; vi < nv; vi++) hz[vi] = HazeF(P[vi].z);
    Vtx Q[121];
    auto emit = [&](int p, bool lit) {
        if (g_nVtxLeft < gx * gy * 6) return;
        g_nVtxLeft -= gx * gy * 6;
        std::vector<Vtx>& v = acc[(lit ? 4 : 0) + p];
        auto c8 = [](float x) { return uint32_t(std::min(1.f, std::max(0.f, x)) * 255.f + 0.5f); };
        const float su = L.nsu[p], sv = L.nsv[p], bu = L.nbu[p] - L.bu * su, bv = L.nbv[p] - L.bv * sv;
        const float kA = kShade * float(L.alpha) / 255.f;
        for (int vi = 0; vi < nv; vi++) {
            Vtx& q = Q[vi];
            q = P[vi];
            q.u = bu + q.u * su; q.v = bv + q.v * sv;
            if (lit) q.col = L.alpha << 24 | c8(A[p][vi][0] * kLit) << 16 | c8(A[p][vi][1] * kLit) << 8 | c8(A[p][vi][2] * kLit);
            else q.col = c8(D[p][vi] * kA) << 24;
            if (const float hf = hz[vi]; hf >= 0.004f) {   // (haze: the added light fades; the shade blends to the haze)
                if (lit) q.col = ScaleRgb(q.col, 1.f - hf); else q.pad = (q.pad & 0xFF000000u) | HazeRgb(hf);
            }
        }
        const size_t at0 = v.size();
        v.resize(at0 + size_t(gx * gy * 6));
        Vtx* o = v.data() + at0;
        for (int j = 0; j < gy; j++)
            for (int i = 0; i < gx; i++) {
                const int ia = j * (gx + 1) + i, ib = ia + gx + 1;
                const Vtx &a = Q[ia], &b = Q[ib], &cc = Q[ia + 1], &d = Q[ib + 1];
                o[0] = a; o[1] = cc; o[2] = b; o[3] = d; o[4] = b; o[5] = cc;
                o += 6;
            }
    };
    auto any = [&](int p, bool lit) {
        for (int vi = 0; vi < nv; vi++) if (lit ? std::max(A[p][vi][0], std::max(A[p][vi][1], A[p][vi][2])) * kLit > 0.01f : D[p][vi] * kShade > 0.01f) return true;
        return false;
    };
    for (int p = 0; p < 4; p++) if (any(p, false)) emit(p, false);
    for (int p = 0; p < 4; p++) if (any(p, true)) emit(p, true);
}
void FlushNormals(std::vector<uint8_t>& o, int& n, const DrawLayer& L, std::vector<Vtx> (&acc)[8]) {
    auto draw = [&](int i) {
        if (acc[i].empty() || g_nDrawLeft <= 0) return false;
        g_nDrawLeft--;
        Cmd(o, n, kDrawKind, acc[i].data(), uint32_t(acc[i].size() * sizeof(Vtx)), uint32_t(acc[i].size()), L.ntex[i & 3]);
        InterlockedIncrement(&g_cntNorm);
        return true;
    };
    for (int p = 0; p < 4; p++) draw(p);   // shade (alpha blend: the state in force)
    bool added = false;
    for (int p = 4; p < 8; p++)
        if (!acc[p].empty() && g_nDrawLeft > 0) {
            if (!added) { StateE(o, n, 1, 0x12); added = true; }   // light: additive
            draw(p);
        }
    if (added) StateE(o, n, 1, 0x32);
}

// A model layer: every vertex turned (yaw / pitch / roll + spins x time), scaled and placed like a picture at its depth
// (x / y / size x k: the same on screen at any depth), lit per vertex by the stage lights ("light" of it; a baked
// normal map already has the key lights), drawn as triangle lists in the game's winding (OBJ's counter-clockwise
// becomes clockwise on screen), depth-tested and (solid ones) depth-writing: state 8 = 1 (see EmitModel's end).
// a + (b - a) * f, every field (the colour per channel)
Vtx LerpVtx(const Vtx& a, const Vtx& b, float f) {
    auto lf = [f](float x, float y) { return x + (y - x) * f; };
    Vtx v = a;
    v.x = lf(a.x, b.x); v.y = lf(a.y, b.y); v.z = lf(a.z, b.z);
    v.nx = lf(a.nx, b.nx); v.ny = lf(a.ny, b.ny); v.nz = lf(a.nz, b.nz);
    v.u = lf(a.u, b.u); v.v = lf(a.v, b.v);
    if (a.col == b.col) return v;   // (the same result, without the rounding calls)
    v.col = 0;
    for (int s = 0; s < 32; s += 8)
        v.col |= RoundPos(lf(float((a.col >> s) & 255), float((b.col >> s) & 255))) << s;
    return v;
}
// Speed (2026-12-24: the desert's 18 000 triangles cost 8 - 10 ms a frame): each OBJ vertex is transformed / lit once a
// frame (VtxCache, by MeshVtx::vi), whole boxes of triangles off screen are skipped, the buffers are kept between frames
// (a fresh megabyte a frame costs page faults) and a triangle inside one copy of a tiled picture is not cut. The vertices
// written are the same, bit for bit (tested against the old code on every kind of layer).
struct VtxCache { uint32_t gen = 0; uint8_t code = 0, lit = 0; float rawY = 0; Vtx v{}; float nx = 0, ny = 0, nz = 0; uint32_t rgb = 0; };
struct TilePoly { int n; Vtx p[12]; };
constexpr size_t kTilePolys = 256;
void EmitModel(std::vector<uint8_t>& o, int& n, const DrawLayer& L) {
    if (!L.mesh || L.mesh->v.empty()) return;
    const double now = ModelTime(L);
    // world = M * model point (its keys / spins / bob and its parents' motion); normals: M's 3 x 3, normalised
    const M34 M = ModelWorld(L, now);
    const float* A = M.a;
    const float lt = L.light;
    // the screen shake as on a picture at its depth (2026-12-07: the 3D arch's rune glow is a picture over it)
    const float shk = L.noShake ? 0.f : (kCamDist - LayerZ(L.depth)) / kCamDist, shx = g_shx * shk, shy = g_shy * shk;
    const size_t nv = L.mesh->v.size();
    // a frame sheet: the frame shown now (as EmitLayerIn), as an offset from the first cell's uvs
    float du = 0.f, dv = 0.f;
    if (L.frames > 1 && !L.endMs.empty() && L.endMs.back() > 0) {
        const double ft = std::max(0.0, NowMs() - (L.ft0 > 0 ? L.ft0 : AnimStart(L)));
        const int t = L.once ? int(std::min(ft, double(L.endMs.back() - 1))) : int(std::fmod(ft, double(L.endMs.back())));
        int f = 0;
        while (f < L.frames - 1 && t >= L.endMs[size_t(f)]) f++;
        du = float(f % L.cols) * L.u1; dv = float(f / L.cols) * L.v1;
    }
    thread_local std::vector<Vtx> outBuf;       // kept: grown, never cleared
    thread_local std::vector<VtxCache> cacheBuf;
    thread_local uint32_t cacheGen = 0;
    std::vector<Vtx>& out = outBuf;
    size_t nOut = 0;
    if (out.size() < 3000) out.resize(3000);
    // "wave" (each vertex's y bob, out of step by waveStep per OBJ vertex) and the uv scroll (LayerDef)
    const double wph = 6.283185307179586 * std::fmod(now / double(L.waveT), 1.0), wstep = double(L.waveStep) * 0.017453292519943295;
    float scU = float(std::fmod(double(L.uvSU) * now, 1.0)), scV = float(std::fmod(double(L.uvSV) * now, 1.0));
    if (L.keySlide) { float kv[9]; SampleKeys(L.pose, ModelTime(L), kv); scU = std::fmod(scU + kv[7], 1.f); scV = std::fmod(scV + kv[8], 1.f); }
    // the shape shown now ("poses") and the brightness pulse
    int pose = 0;
    float poseF = 0.f;   // with poseBlend: how far into the next shape
    if (!L.poseEnd.empty() && L.poseEnd.back() > 0) {
        const double t = std::fmod(now * 1000.0, double(L.poseEnd.back()));
        while (pose + 1 < int(L.poseEnd.size()) && t >= L.poseEnd[size_t(pose)]) pose++;
        const double t0 = pose ? L.poseEnd[size_t(pose) - 1] : 0, t1 = L.poseEnd[size_t(pose)];
        if (t1 > t0) poseF = float((t - t0) / (t1 - t0));
    }
    // blending: every shape has the same vertices in the same order (nPer each), so vertex i of the next shape is i + nPer
    const int nPoses = L.poseEnd.empty() ? 1 : int(L.poseEnd.size());
    const size_t nPer = nPoses > 1 && L.poseBlend && nv % size_t(nPoses) == 0 ? nv / size_t(nPoses) : 0;
    const long long nextOff = nPer ? (long long(pose + 1 < nPoses ? pose + 1 : 0) - pose) * (long long)nPer : 0;
    float pulseW = 0.5f + 0.5f * float(std::sin(6.283185307179586 * (now / double(L.pulseT) + double(L.pulsePhase))));
    if (L.pulsePow > 1.f) pulseW = std::pow(pulseW, L.pulsePow);
    const float pulseF = L.pulse > 0.f ? 1.f - L.pulse * (1.f - pulseW) : 1.f;
    // Hero Clash zoom growth (LayerDef zoomGrow): as atmos.cpp BigSky / the airship's skyFix do on the built-in stages
    float gkx = 1.f, gky = 1.f, gkz = 1.f, gDark = 0.f;
    if (L.zoomGrow > 0.f) {
        const float zm = atmos::DrawZoom(), k = std::max(1.f, zm * L.zoomGrow);
        if (L.zoomGrowZ) {
            const float amt = g_ovBase >= 0 ? stagecfg::AuroraSize(int(g_ovBase)) / 100.f : 1.f;
            const float ramp = std::max(0.f, std::min(1.f, (k - 1.f) / std::max(0.01f, 3.f * L.zoomGrow - 1.f)));
            const float kw0 = k * (1.f + (L.zoomGrowWide - 1.f) * ramp);
            gky = 1.f + (k - 1.f) * amt; gkx = gkz = 1.f + (kw0 - 1.f) * amt;
        } else gkx = gky = k;
        if (L.zoomDark >= 0) gDark = std::max(0.f, std::min(1.f, (k - 1.f) / std::max(0.01f, 3.f * L.zoomGrow - 1.f)));
    }
    int side = L.twoSided ? 0 : 1;   // the triangle's side drawn: 1 front, -1 back, 0 both (camera unknown)
    auto emit = [&](const Vtx& a, const Vtx& b, const Vtx& c) {
        if (nOut + 6 > out.size()) out.resize(out.size() * 2);
        Vtx* w = out.data() + nOut;
        if (side >= 0) { w[0] = a; w[1] = c; w[2] = b; w += 3; nOut += 3; }   // the game's winding
        if (side <= 0) { w[0] = a; w[1] = b; w[2] = c; nOut += 3; }
    };
    auto putF = [&](const Vtx& a0, const Vtx& b0, const Vtx& c0) {
        if (!L.floorCut || (a0.y >= 0.f && b0.y >= 0.f && c0.y >= 0.f)) { emit(a0, b0, c0); return; }
        // "Over, cut at its depth" (TheSplitScreenGuy 2026-12-06, for models): only the part above the floor (y >= 0); the
        // triangle clipped against that plane (Sutherland-Hodgman, order kept) and fanned
        const Vtx t[3] = {a0, b0, c0};
        Vtx p[4];
        int np = 0;
        for (int c = 0; c < 3; c++) {
            const Vtx &a = t[c], &b = t[(c + 1) % 3];
            if (a.y >= 0.f) p[np++] = a;
            if ((a.y >= 0.f) != (b.y >= 0.f)) p[np++] = LerpVtx(a, b, a.y / (a.y - b.y));
        }
        for (int c = 1; c + 1 < np; c++) emit(p[0], p[c], p[c + 1]);
    };
    // near plane (2026-12-10, River Raft's river: huge triangles reaching behind the camera were dropped whole): the
    // part in front of z = kNearZ only
    constexpr float kNearZ = kCamDist - 250.f;   // (30 left a hard line: points that near the camera land far off screen)
    auto put = [&](const Vtx& a0, const Vtx& b0, const Vtx& c0) {
        if (a0.z <= kNearZ && b0.z <= kNearZ && c0.z <= kNearZ) { putF(a0, b0, c0); return; }
        const Vtx t[3] = {a0, b0, c0};
        Vtx p[4];
        int np = 0;
        for (int c = 0; c < 3; c++) {
            const Vtx &a = t[c], &b = t[(c + 1) % 3];
            if (a.z <= kNearZ) p[np++] = a;
            if ((a.z <= kNearZ) != (b.z <= kNearZ)) p[np++] = LerpVtx(a, b, (a.z - kNearZ) / (a.z - b.z));
        }
        for (int c = 1; c + 1 < np; c++) putF(p[0], p[c], p[c + 1]);
    };
    // tiling (2026-12-08): the atlas page can't repeat a picture, so a triangle whose uvs cross whole numbers is
    // cut along those lines (u, then v) and each piece's uvs folded back into one copy of the picture
    thread_local std::vector<TilePoly> tq;
    if (L.tile && tq.size() < kTilePolys + 1) tq.resize(kTilePolys + 1);   // (+ 1: the piece being cut off)
    auto split = [](const TilePoly& in, int ax, float line, TilePoly& lo, TilePoly& hi) {
        lo.n = hi.n = 0;
        for (int c = 0; c < in.n; c++) {
            const Vtx &a = in.p[c], &b = in.p[c + 1 < in.n ? c + 1 : 0];
            const float av = ax ? a.v : a.u, bv = ax ? b.v : b.u;
            if (av < line) { if (lo.n < 12) lo.p[lo.n++] = a; } else if (hi.n < 12) hi.p[hi.n++] = a;
            if ((av < line) != (bv < line)) {
                Vtx m = LerpVtx(a, b, (line - av) / (bv - av));
                if (ax) m.v = line; else m.u = line;
                if (lo.n < 12) lo.p[lo.n++] = m;
                if (hi.n < 12) hi.p[hi.n++] = m;
            }
        }
    };
    auto fold = [&](Vtx* p, int np) {   // a piece's uvs into one copy of the picture
        float cu = 0, cv = 0;
        for (int c = 0; c < np; c++) { cu += p[c].u; cv += p[c].v; }
        const float fu = std::floor(cu / float(np)), fv = std::floor(cv / float(np));
        for (int c = 0; c < np; c++) {
            Vtx& v = p[c];
            v.u = L.mbu + std::max(L.mhu, std::min(L.msu - L.mhu, (v.u - fu) * L.msu)) + du;
            v.v = L.mbv + std::max(L.mhv, std::min(L.msv - L.mhv, (v.v - fv) * L.msv)) + dv;
        }
    };
    auto putTiled = [&](Vtx* t) {
        auto crosses = [](float a, float b, float c) {   // a whole number inside its range (as the cut's test below)
            const float mn = std::min(std::min(a, b), c), mx = std::max(std::max(a, b), c);
            return std::floor(mn) + 1.f < mx - 1e-5f;
        };
        if (!crosses(t[0].u, t[1].u, t[2].u) && !crosses(t[0].v, t[1].v, t[2].v)) {   // most: nothing to cut
            fold(t, 3);
            put(t[0], t[1], t[2]);
            return;
        }
        size_t nq = 1;
        tq[0].n = 3; tq[0].p[0] = t[0]; tq[0].p[1] = t[1]; tq[0].p[2] = t[2];
        for (int ax = 0; ax < 2; ax++)
            for (size_t k = 0; k < nq; k++) {
                float mn = 1e30f, mx = -1e30f;
                for (int c = 0; c < tq[k].n; c++) { const float a = ax ? tq[k].p[c].v : tq[k].p[c].u; mn = std::min(mn, a); mx = std::max(mx, a); }
                const float line = std::floor(mn) + 1.f;
                if (line < mx - 1e-5f && nq < kTilePolys) {
                    TilePoly lo;
                    split(tq[k], ax, line, lo, tq[nq]);
                    tq[k].n = lo.n;
                    for (int c = 0; c < lo.n; c++) tq[k].p[c] = lo.p[c];
                    if (tq[nq].n >= 3) nq++;
                }
            }
        for (size_t k = 0; k < nq; k++) {
            TilePoly& q = tq[k];
            if (q.n < 3) continue;
            fold(q.p, q.n);
            for (int c = 1; c + 1 < q.n; c++) put(q.p[0], q.p[c], q.p[c + 1]);
        }
    };
    // one OBJ vertex = one entry (blended shapes: per corner, their partners are paired by corner - unless WeldMesh matched
    // the corners in every shape)
    const bool blend = nPer && poseF > 0.f, byVi = (!blend || L.mesh->blendVi) && L.mesh->nvi > 0;
    if (byVi && cacheBuf.size() < size_t(L.mesh->nvi)) cacheBuf.resize(size_t(L.mesh->nvi));
    if (++cacheGen == 0) { for (VtxCache& c : cacheBuf) c.gen = 0; cacheGen = 1; }
    const uint32_t gen = cacheGen;
    VtxCache* const cache = cacheBuf.data();
    VtxCache own[3];
    enum : uint8_t { kBehind = 1, kLeft = 2, kRight = 4, kDown = 8, kUp = 16 };
    // the point lights that can reach it (its bounding ball; "wave" / zoomGrow move points out of that: all of them)
    thread_local std::vector<const NLight*> pts;
    pts.clear();
    if (lt > 0.f && !g_mPts.empty()) {
        const bool ball = L.wave == 0.f && L.zoomGrow <= 0.f;
        const float R = std::sqrt(A[0] * A[0] + A[1] * A[1] + A[2] * A[2] + A[4] * A[4] + A[5] * A[5] + A[6] * A[6] + A[8] * A[8] + A[9] * A[9] + A[10] * A[10]) *
                        std::max(std::fabs(L.msx), std::max(std::fabs(L.msy), std::fabs(L.msz))) * L.mesh->rad * 1.001f + 1.f;
        for (const NLight& p : g_mPts) {
            const float dx = p.x - A[3] - shx, dy = p.y - A[7] - shy, dz = p.z - A[11], far1 = (p.rad + R) * 1.001f;
            if (!ball || dx * dx + dy * dy + dz * dz <= far1 * far1) pts.push_back(&p);
        }
    }
    auto place = [&](VtxCache& e, const MeshVtx& m) {   // its world place, which sides of the screen it is past
        // the stretch (scaleX / Y / Z) in the model's own space; its normals by the inverse stretch
        float mx = m.x * L.msx, mz = m.z * L.msz, my = (L.wave != 0.f ? m.y + L.wave * float(std::sin(wph + wstep * double(m.vi))) : m.y) * L.msy;
        e.rawY = my;
        if (L.zoomGrowZ) { mx = L.zoomGrowX + (mx - L.zoomGrowX) * gkx; my = L.zoomGrowY + (my - L.zoomGrowY) * gky; mz = L.zoomGrowAtZ + (mz - L.zoomGrowAtZ) * gkz; }
        else if (gkx != 1.f) { mx = L.zoomGrowX + (mx - L.zoomGrowX) * gkx; my = L.zoomGrowY + (my - L.zoomGrowY) * gky; }
        Vtx& v = e.v;
        v.x = A[0] * mx + A[1] * my + A[2] * mz + A[3] + shx;
        v.y = A[4] * mx + A[5] * my + A[6] * mz + A[7] + shy;
        v.z = A[8] * mx + A[9] * my + A[10] * mz + A[11];
        e.code = 0; e.lit = 0;
        if (g_mcam.on) {
            const float* c = g_mcam.m;
            const float cw = v.x * c[3] + v.y * c[7] + v.z * c[11] + c[15], lim = cw * 1.1f;   // (a little past the edges)
            const float cx = v.x * c[0] + v.y * c[4] + v.z * c[8] + c[12], cy = v.x * c[1] + v.y * c[5] + v.z * c[9] + c[13];
            e.code = uint8_t((cw <= 0.f ? kBehind : 0) | (cx < -lim ? kLeft : 0) | (cx > lim ? kRight : 0) | (cy < -lim ? kDown : 0) | (cy > lim ? kUp : 0));
        }
    };
    auto shade = [&](VtxCache& e, const MeshVtx& m) {   // its normal, colour, haze (kept while the corner's normal / colour are the same)
        if (e.lit && e.rgb == m.rgb && memcmp(&e.nx, &m.nx, 4) == 0 && memcmp(&e.ny, &m.ny, 4) == 0 && memcmp(&e.nz, &m.nz, 4) == 0) return;
        e.lit = 1; e.rgb = m.rgb; e.nx = m.nx; e.ny = m.ny; e.nz = m.nz;
        const float myRaw = e.rawY;
        Vtx& v = e.v;
        const float mnx = m.nx / L.msx, mny = m.ny / L.msy, mnz = m.nz / L.msz;
        float nx = A[0] * mnx + A[1] * mny + A[2] * mnz, ny = A[4] * mnx + A[5] * mny + A[6] * mnz, nz = A[8] * mnx + A[9] * mny + A[10] * mnz;
        { const float nl = std::sqrt(nx * nx + ny * ny + nz * nz); if (nl > 1e-12f) { nx /= nl; ny /= nl; nz /= nl; } }
        v.nx = nx; v.ny = ny; v.nz = nz;
        float l[3] = {1.f, 1.f, 1.f};
        if (lt > 0.f) {
            float c3[3] = {0, 0, 0};
            if (!L.baked) {
                c3[0] = g_mAmb[0]; c3[1] = g_mAmb[1]; c3[2] = g_mAmb[2];
                for (const KeyDir& kd : g_mKeys) {
                    const float d = std::max(0.f, nx * kd.x + ny * kd.y + nz * kd.z);
                    c3[0] += d * kd.r; c3[1] += d * kd.g; c3[2] += d * kd.b;
                }
            } else { c3[0] = c3[1] = c3[2] = 1.f; }
            for (const NLight* pp : pts) {
                const NLight& p = *pp;
                const float dx = p.x - v.x, dy = p.y - v.y, dz = p.z - v.z, dd = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (dd >= p.rad || dd < 1e-3f) continue;
                const float a = (1.f - dd / p.rad) * (1.f - dd / p.rad) * std::max(0.f, (nx * dx + ny * dy + nz * dz) / dd);
                c3[0] += a * p.r; c3[1] += a * p.g; c3[2] += a * p.b;
            }
            for (int q = 0; q < 3; q++) l[q] = std::min(1.6f, (1.f - lt) + lt * c3[q]);
        }
        const uint32_t base = m.rgb;
        auto ch = [&](int sft, float f) { return uint32_t(std::min(255.f, float((base >> sft) & 255) * float((L.rgb >> sft) & 255) / 255.f * f * pulseF)) << sft; };
        v.col = L.alpha << 24 | ch(16, l[0]) | ch(8, l[1]) | ch(0, l[2]);
        if (gDark > 0.f) {   // zoomDark: towards the colour by the vertex's own (ungrown) height
            const float s = L.zoomDarkTo > L.zoomDarkFrom ? std::max(0.f, std::min(1.f, (myRaw - L.zoomDarkFrom) / (L.zoomDarkTo - L.zoomDarkFrom))) : 1.f;
            const float a = gDark * s * s * (3.f - 2.f * s);
            auto mixc = [&](int sft) { const float c0 = float((v.col >> sft) & 255), c1 = float((uint32_t(L.zoomDark) >> sft) & 255); return uint32_t(c0 + (c1 - c0) * a) << sft; };
            v.col = (v.col & 0xFF000000u) | mixc(16) | mixc(8) | mixc(0);
        }
        v.pad = L.mark;
        HazeVtx(v);
    };
    // the screen's edges in the model's own space (a, b, c, d: a x + b y + c z + d > 0 = past that edge; [4] = in front of
    // the camera), for the boxes. Only when the vertices are the plain M x point.
    const size_t perBox = kBoxTris * 3;
    const bool boxes = g_mcam.on && !blend && L.wave == 0.f && !L.zoomGrowZ && gkx == 1.f && L.mesh->boxes.size() * perBox >= nv;
    float pl[5][4], err[5];
    if (boxes) {
        const float* c = g_mcam.m;
        for (int e = 0; e < 5; e++) {
            float w[4];
            for (int q = 0; q < 4; q++) {
                const float cw = c[q * 4 + 3], cx = c[q * 4], cy = c[q * 4 + 1];
                w[q] = e == 4 ? cw : (e == 0 ? -cx : e == 1 ? cx : e == 2 ? -cy : cy) - 1.1f * cw;
            }
            pl[e][0] = (w[0] * A[0] + w[1] * A[4] + w[2] * A[8]) * L.msx;
            pl[e][1] = (w[0] * A[1] + w[1] * A[5] + w[2] * A[9]) * L.msy;
            pl[e][2] = (w[0] * A[2] + w[1] * A[6] + w[2] * A[10]) * L.msz;
            const float tx = A[3] + shx, ty = A[7] + shy, tz = A[11];
            pl[e][3] = w[0] * tx + w[1] * ty + w[2] * tz + w[3];
            // far more than the rounding of the sums here and of the per-vertex test: a box is only skipped when it is clear
            err[e] = 1e-4f * (std::fabs(w[0] * tx) + std::fabs(w[1] * ty) + std::fabs(w[2] * tz) + std::fabs(w[3]) +
                              (std::fabs(w[0]) + std::fabs(w[1]) + std::fabs(w[2])) * L.mesh->rad *
                              (std::fabs(A[0]) + std::fabs(A[1]) + std::fabs(A[2]) + std::fabs(A[4]) + std::fabs(A[5]) + std::fabs(A[6]) + std::fabs(A[8]) + std::fabs(A[9]) + std::fabs(A[10])) *
                              std::max(std::fabs(L.msx), std::max(std::fabs(L.msy), std::fabs(L.msz))));
        }
    }
    auto boxOff = [&](const MeshBox& b) {
        auto range = [&](int e, bool hi) {   // the smallest (largest) value over the box
            float s = pl[e][3];
            for (int q = 0; q < 3; q++) s += pl[e][q] * ((pl[e][q] > 0.f) == hi ? b.hi[q] : b.lo[q]);
            return s;
        };
        if (range(4, true) < -err[4]) return true;    // all behind the camera
        if (range(4, false) <= err[4]) return false;  // some of it is
        for (int e = 0; e < 4; e++) if (range(e, false) > err[e]) return true;
        return false;
    };
    for (size_t i = 0; i + 2 < nv; i += 3) {
        if (boxes && i % perBox == 0 && boxOff(L.mesh->boxes[i / perBox])) { i += perBox - 3; continue; }
        const MeshVtx* mv = &L.mesh->v[i];
        if (mv[0].fr != pose) continue;
        MeshVtx tm[3];
        if (blend) {
            for (int c = 0; c < 3; c++) {
                MeshVtx& m = tm[c];
                m = mv[c];
                const MeshVtx& m2 = L.mesh->v[size_t((long long)(i + size_t(c)) + nextOff)];
                m.x += (m2.x - m.x) * poseF; m.y += (m2.y - m.y) * poseF; m.z += (m2.z - m.z) * poseF;
                m.nx += (m2.nx - m.nx) * poseF; m.ny += (m2.ny - m.ny) * poseF; m.nz += (m2.nz - m.nz) * poseF;
            }
            mv = tm;
        }
        VtxCache* e[3];
        for (int c = 0; c < 3; c++) {
            e[c] = byVi ? &cache[mv[c].vi] : &own[c];
            if (!byVi || e[c]->gen != gen) { place(*e[c], mv[c]); e[c]->gen = gen; }
        }
        if (g_mcam.on) {   // off screen / facing away: not lit, not drawn, not counted
            const int all = e[0]->code & e[1]->code & e[2]->code, any = e[0]->code | e[1]->code | e[2]->code;
            if ((all & kBehind) || (!(any & kBehind) && all)) continue;
            const Vtx &a = e[0]->v, &b = e[1]->v, &c = e[2]->v;
            const float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z, wx = c.x - a.x, wy = c.y - a.y, wz = c.z - a.z;
            const float dd = (uy * wz - uz * wy) * (g_mcam.eye[0] - a.x) + (uz * wx - ux * wz) * (g_mcam.eye[1] - a.y) + (ux * wy - uy * wx) * (g_mcam.eye[2] - a.z);
            if (dd == 0.f || (dd < 0.f && !L.twoSided)) continue;
            if (L.twoSided) side = dd > 0.f ? 1 : -1;
        }
        Vtx t[3];
        for (int c = 0; c < 3; c++) {
            const MeshVtx& m = mv[c];
            shade(*e[c], m);
            t[c] = e[c]->v;
            if (L.tile) { t[c].u = m.ru + scU; t[c].v = m.rv + scV; } else { t[c].u = m.u + du; t[c].v = m.v + dv; }
        }
        if (L.tile) putTiled(t); else put(t[0], t[1], t[2]);
    }
    if (int(nOut) > g_mVtxLeft) {
        static DWORD lastLog2 = 0;
        if (GetTickCount() - lastLog2 > 10000) { lastLog2 = GetTickCount(); Logf("customstage: models over the %d vertices a frame: \"%s\" (%zu vertices) not drawn", g_mVtxMax, L.label.c_str(), nOut); }
        return;
    }
    g_mVtxLeft -= int(nOut);
    if (!nOut) return;
    // Depth (2026-12-06, found by logging the D3D11 depth-stencil state at the ring's draws, shaderfx): state 8
    // picks it - 0 = depth off, 1 = test + write (LESS_EQUAL), 2 = test, no write (what Setup gives every layer),
    // 3 / 4 = test + write with stencil; state 9 (PVR list type) does not change it. Solid models (full opacity)
    // test + write, so a model behind another is hidden whatever their drawing order (the holo ring's back half
    // behind the hero tower, TheSplitScreenGuy); see-through ones (rings, beams, glows) only test, so they never block what is
    // behind them; "depthTest": false = depth off.
    // additive models (2026-12-08, TheSplitScreenGuy: the decoded Cave (Lava)'s glow cracks / statue eyes drew their black as
    // paint - emission textures, black = nothing added): blended like additive pictures, depth test without write
    const uint32_t depthMode = !L.depthTest ? 0u : (L.alpha >= 255 && !L.additive) ? 1u : 2u;
    if (L.additive) StateE(o, n, 1, 0x12);
    if (L.depthTest) StateE(o, n, 9, 2);
    if (depthMode != 2) StateE(o, n, 8, depthMode);
    constexpr size_t kChunk = 3000;   // vertices per draw
    for (size_t at = 0; at < nOut; at += kChunk) {
        const size_t cnt = std::min(kChunk, nOut - at);
        Cmd(o, n, kDrawKind, out.data() + at, uint32_t(cnt * sizeof(Vtx)), uint32_t(cnt), L.tex);
    }
    if (L.depthTest) StateE(o, n, 9, 1);
    if (depthMode != 2) StateE(o, n, 8, 2);
    if (L.additive) StateE(o, n, 1, 0x32);
}
// Where the stage's time goes: party.ini [debug] stageProf=1 -> every 10 s the parts of Rewrite and the ten costliest
// layers in the log (2026-12-25; draw thread only)
struct StageProf {
    enum { kPre, kFx, kLights, kLayers, kInner, kShadow, kDraw, kParts };
    bool on = false; ULONGLONG readAt = 0, since = 0; double part[kParts] = {}; int calls = 0;
    struct Lay { double ms = 0; long long bytes = 0; int n = 0; char name[40] = {}; } lay[512];
} g_prof;
void ProfTick() {
    StageProf& P = g_prof;
    const ULONGLONG now = GetTickCount64();
    if (now - P.readAt > 1000) {
        P.readAt = now;
        const bool on = !input::IniPath().empty() && GetPrivateProfileIntW(L"debug", L"stageProf", 0, input::IniPath().c_str()) != 0;
        if (on != P.on) { P = StageProf{}; P.on = on; P.readAt = P.since = now; }
    }
    if (!P.on) return;
    P.calls++;
    if (now - P.since < 10000) return;
    const double c = P.calls;
    Logf("stageprof: %d calls, ms a call: scan %.3f, effects %.3f, lights %.3f, layers %.3f, all of the rewrite %.3f, shadow walls %.3f, stage data %.3f", P.calls,
         P.part[0] / c, P.part[1] / c, P.part[2] / c, P.part[3] / c, P.part[4] / c, P.part[5] / c, P.part[6] / c);
    for (int k = 0; k < 10; k++) {
        int b = -1;
        for (int i = 0; i < 512; i++) if (P.lay[i].n && (b < 0 || P.lay[i].ms > P.lay[b].ms)) b = i;
        if (b < 0) break;
        Logf("stageprof:   %.3f ms, %lld KB a call: %s", P.lay[b].ms / c, P.lay[b].bytes / P.calls / 1024, P.lay[b].name);
        P.lay[b] = StageProf::Lay{};
    }
    const bool on = P.on; const ULONGLONG r = P.readAt;
    P = StageProf{}; P.on = on; P.readAt = r; P.since = now;
}
void EmitLayerIn(std::vector<uint8_t>& o, int& n, const DrawLayer& L, float p00);
void EmitLayer(std::vector<uint8_t>& o, int& n, const DrawLayer& L, float p00) {
    if (L.platform && PlatformsHidden(L.platAlways)) return;   // (Hero Clash, Platforms OFF on the stage selector)
    uint32_t vt = 0, vw = 0, vh = 0;
    if (L.video && videolayer::Now(*L.video, &vt, &vw, &vh)) {   // the film's own texture, whole, in place of the still picture
        DrawLayer V = L;
        V.video = nullptr; V.tex = vt; V.bu = V.bv = 0.f; V.u1 = V.v1 = 1.f; V.frames = 1; V.hu = 0.5f / vw; V.hv = 0.5f / vh;
        if (V.mesh) { V.tile = true; V.mbu = V.mbv = 0.f; V.msu = V.msv = 1.f; V.mhu = V.hu; V.mhv = V.hv; }   // (a model: its raw uvs, folded into the film)
        EmitLayer(o, n, V, p00);
        return;
    }
    const float amt = g_haze.amt;
    if (L.noHaze) g_haze.amt = 0.f;   // (this layer only)
    const double p0 = g_prof.on ? QpcMs() : 0;
    const size_t s0 = o.size();
    if (L.mesh) EmitModel(o, n, L); else EmitLayerIn(o, n, L, p00);
    if (g_prof.on) {
        const double ms = QpcMs() - p0;
        g_prof.part[StageProf::kLayers] += ms;
        if (L.src >= 0 && L.src < 512) { StageProf::Lay& q = g_prof.lay[L.src]; q.ms += ms; q.bytes += (long long)(o.size() - s0); q.n++; snprintf(q.name, sizeof(q.name), "%d %s%s", L.src, L.mesh ? "model " : "", L.label.c_str()); }
    }
    g_haze.amt = amt;
}
void EmitLayerIn(std::vector<uint8_t>& o, int& n, const DrawLayer& L, float p00) {
    const float z = LayerZ(L.depth), dist = kCamDist - z, k = dist / kCamDist;
    const double now = NowMs();
    float kx = L.x, ky = L.y, ks = L.scale;   // keyframes: x / y / scale now, on the animation's clock (a trigger's "play" restarts both)
    if (!L.pose.keys.empty()) {
        // ("once": held at the last key, as ModelTime - TheSplitScreenGuy 2026-12-09: the giant Sentinel's rise looped in game)
        double tk = std::max(0.0, now - AnimStart(L)) / 1000.0;
        if (L.once) tk = std::min(tk, double(L.pose.keys.back().t) - 1e-4);
        float v[9]; SampleKeys(L.pose, tk, v); kx = v[0] + L.pose.fx; ky = v[1] + L.keyDy + L.pose.fy; ks = v[6] * L.pose.fs;
    }
    const float upt = kUnitsPerTexel * ks * k;
    const float w = L.wTex * upt * L.sx, h = L.hTex * upt * L.sy;
    // the frame shown now, and its place in the sheet
    float u0 = L.bu, v0 = L.bv;
    const LayerDef::CellBox* cell = nullptr;
    if (L.frames > 1 && !L.endMs.empty() && L.endMs.back() > 0) {
        const double ft = std::max(0.0, now - (L.ft0 > 0 ? L.ft0 : AnimStart(L)));   // (t0: a trigger played it; ft0: its frames only)
        const int t = L.once ? int(std::min(ft, double(L.endMs.back() - 1))) : int(std::fmod(ft, double(L.endMs.back())));
        int f = 0;
        while (f < L.frames - 1 && t >= L.endMs[f]) f++;
        const int c = L.order.empty() ? f : int(L.order[size_t(f)]);
        if (!L.boxes.empty()) cell = &L.boxes[size_t(std::min<int>(c, int(L.boxes.size()) - 1))];
        else { u0 += float(c % L.cols) * L.u1; v0 += float(c / L.cols) * L.v1; }
    }
    // the part of the frame drawn: all of it, or a tight cell's box (offsets from the frame's left / top, in units)
    float bx0 = 0.f, bTop = 0.f, bw = w, bh = h, cu1 = L.u1, cv1 = L.v1;
    if (!L.boxes.empty()) {
        if (!cell) cell = &L.boxes[0];
        if (cell->w == 0 || cell->h == 0) return;   // an empty cell (the object is off stage)
        const float ux = upt * L.sx, uy = upt * L.sy;
        bx0 = cell->ox * ux; bTop = cell->oy * uy; bw = cell->w * ux; bh = cell->h * uy;
        if (L.flipX) bx0 = w - bx0 - bw;
        if (L.flipY) bTop = h - bTop - bh;
        u0 = L.bu + cell->x / L.pgw; v0 = L.bv + cell->y / L.pgh; cu1 = cell->w / L.pgw; cv1 = cell->h / L.pgh;
    }
    // auto-scroll: an offset at the fighters' scale (like x / y), kept within one copy so it never runs away
    const float pitch = w + L.gapX * upt * L.sx;   // one copy + the gap after it (gapX)
    float ox = 0, oy = 0;
    if (L.scrollX != 0.f && w > 1.f) ox = float(std::fmod(L.scrollX * kUnitsPerTexel * k * now / 1000.0, double(pitch)));
    if (L.scrollY != 0.f && h > 1.f) oy = float(std::fmod(L.scrollY * kUnitsPerTexel * k * now / 1000.0, double(h)));
    if (L.bob != 0.f) oy += float(L.bob * kUnitsPerTexel * k * BobAt(L, now));
    // "repeatShiftX / Y" (TheSplitScreenGuy 2026-12-18: shift where a repeated picture's copies start): the copies slide by that many
    // picture pixels, the layer itself stays put (its per-floor span below too). Only on the axis that repeats.
    float shY = 0.f;
    if (L.repShiftX != 0.f && L.repeat && w > 1.f) ox = float(std::fmod(double(ox) + double(L.repShiftX) * upt * L.sx, double(pitch)));
    if (L.repShiftY != 0.f && L.repeatY && h > 1.f) { shY = float(std::fmod(double(L.repShiftY) * upt * L.sy, double(h))); if (shY < 0.f) shY += h; }
    const float shk = L.noShake ? 0.f : k, cx = kx * k + ox + g_shx * shk, yb = ky * k + oy + g_shy * shk;   // (shake: the same on screen at every depth)
    const uint32_t col = L.alpha << 24 | L.rgb;
    if (L.additive) StateE(o, n, 1, 0x12);
    // rotation (angle + spin x time) around each copy's centre; the quad's corners are turned in the layer's plane
    const double deg = L.angle + (L.spin != 0.f ? std::fmod(double(L.spin) * now / 1000.0, 360.0) : 0.0);
    const bool turn = std::fabs(deg) > 1e-4;
    const float ca = float(std::cos(deg * 0.017453292519943295)), sa = float(std::sin(deg * 0.017453292519943295));
    const bool tilted = std::fabs(L.tilt) > 0.01f;   // (LayerDef::tilt) the hinge = the base copy's top edge (scroll slides along it)
    const float tc = float(std::cos(L.tilt * 0.017453292519943295)), ts = float(std::sin(L.tilt * 0.017453292519943295));
    const float hinge = L.y * k + h;
    const float halfView = 1400.f + 1.2f * dist / std::max(0.2f, p00);   // the stage's camera range + its half view
    int first = 0, last = 0;
    if (L.repeat && w > 1.f) {
        first = -int(std::ceil((halfView + cx) / pitch)) - 1;
        last = int(std::ceil((halfView - cx) / pitch)) + 1;
    }
    int rFirst = 0, rLast = 0;
    float yTop = 1e30f, yBot = -1e30f;   // "repeatYPerFloor": copies stop at the top of the layer's own floor (cut there)
    if (L.repeatY && h > 1.f) {   // up / down copies over the view's height around the camera (y ~ 0 .. 1200 at k = 1)
        const float lo = -400.f * k - halfView * 0.6f, hi = 1600.f * k + halfView * 0.6f;
        rFirst = int(std::floor((lo - yb) / h)) - 1;
        rLast = int(std::ceil((hi - yb) / h)) + 1;
        const float span = g_fbRepeatDrop * L.dropRate * k;   // one floor's height at this depth (BuildFx: 0 = off)
        if (span > 1.f) {   // only from where it is placed (copy 0) up through its floor - it moves with the break like any picture
            yTop = yb + span;
            if (shY > 0.f) yBot = yb;   // (shifted copies: the one below the base fills the bottom, cut at the base)
            rFirst = std::max(rFirst, shY > 0.f ? -1 : 0);
            rLast = std::min(rLast, int(std::ceil(span / h)) - 1);
            if (rLast < rFirst) { rFirst = 0; rLast = -1; }
        }
    }
    if (last - first > 400) last = first + 400;      // a tiny repeated picture far back: capped
    if ((rLast - rFirst + 1) * (last - first + 1) > 2400) rLast = rFirst + std::max(0, 2400 / (last - first + 1) - 1);
    const int copies = (rLast - rFirst + 1) * (last - first + 1);
    // thickness slices: a step of ~5 world units, 2..16, at most ~240 slice quads for the whole layer
    // stepped: <= 16 slices ~5 units apart; smooth: <= 72 slices ~1.2 units apart (more draws)
    const int maxSl = L.extrudeSmooth ? 72 : 16, budget = L.extrudeSmooth ? 960 : 240;
    int slices = L.extrude > 0.5f ? std::max(1, std::min(std::min(maxSl, int(std::ceil(L.extrude / (L.extrudeSmooth ? 1.2f : 5.f)))), budget / std::max(1, copies))) : 0;
    if (gpuab::Off(gpuab::kNoThickness)) slices = std::min(slices, 1);
    static int noCap = 0;
    static ULONGLONG capRead = 0;
    if (GetTickCount64() - capRead > 1000) {   // tests: party.ini [debug] noSliceCap=1 turns the limit below off
        capRead = GetTickCount64();
        noCap = input::IniPath().empty() ? 0 : int(GetPrivateProfileIntW(L"debug", L"noSliceCap", 0, input::IniPath().c_str()));
    }
    if (slices > 1 && !noCap) {
        // No more slices than the screen can show (TheSplitScreenGuy 2026-12-05: Titan stuttered - its far, huge Giant star had 54
        // smooth slices, each a full overdraw of the picture). How far the farthest edge moves between the front face
        // and the back one, in pixels of the 1280-wide picture (camera range ~1400 sideways, ~800 up / down): smooth
        // = a slice per pixel, stepped = one per 4 px. A far layer's thickness is only a few pixels deep on screen.
        const float r = std::hypot(w * 0.5f + 1400.f, h * 0.5f + 800.f);
        const float px = r * L.extrude / (dist * (dist + L.extrude)) * 640.f * std::max(0.05f, p00);
        slices = std::max(1, std::min(slices, int(std::ceil(px / (L.extrudeSmooth ? 1.f : 4.f)))));
    }
    thread_local std::vector<Vtx> nacc[8];   // relief triangles of all copies, per pass (FlushNormals; kept: no allocations a frame)
    for (std::vector<Vtx>& v : nacc) v.clear();
    for (int r = rFirst; r <= rLast; r++) {
        const float y1c = yb + shY + r * h + h - bTop, y0 = y1c - bh;
        for (int i = first; i <= last; i++) {
            const float x0 = cx - w * 0.5f + i * pitch + bx0, x1 = x0 + bw;
            float ua = u0 + L.hu, ub = u0 + cu1 - L.hu, va = v0 + L.hv, vb = v0 + cv1 - L.hv, yLo = y0, y1 = y1c;
            if (L.flipX) std::swap(ua, ub);
            if (L.flipY) std::swap(va, vb);
            if (y1 > yTop && !turn && !tilted) {   // "repeatYPerFloor": the top copy is cut at its floor's top
                if (yLo >= yTop) continue;
                va = vb + (va - vb) * (yTop - yLo) / (y1 - yLo); y1 = yTop;
            }
            if (yLo < yBot && !turn && !tilted) {   // (repeatShiftY with a per-floor span: the bottom copy is cut at the base)
                if (y1 <= yBot) continue;
                vb = va + (vb - va) * (y1 - yBot) / (y1 - yLo); yLo = yBot;
            }
            if (L.floorCut && !turn && !tilted) {   // cut at the ground line: the part below it is under the nearer floor
                if (y1 <= 0.f) continue;
                if (yLo < 0.f) { vb = va + (vb - va) * y1 / (y1 - yLo); yLo = 0.f; }
            }
            Vtx c[4] = {{x0, y1, z, 0, 0, 1, ua, va, col, 0}, {x0, yLo, z, 0, 0, 1, ua, vb, col, 0},
                        {x1, y1, z, 0, 0, 1, ub, va, col, 0}, {x1, yLo, z, 0, 0, 1, ub, vb, col, 0}};
            if (turn) {   // counter-clockwise for + degrees (y is up)
                const float mx = (x0 + x1) * 0.5f, my = (y0 + y1) * 0.5f;
                for (Vtx& v : c) {
                    const float dx = v.x - mx, dy = v.y - my;
                    v.x = mx + dx * ca - dy * sa; v.y = my + dx * sa + dy * ca;
                }
            }
            if (tilted) {   // hinged on the base copy's top edge: below it swings toward the camera (+), above it away
                for (Vtx& v : c) {
                    const float d = hinge - v.y;
                    v.y = hinge - d * tc; v.z = z + d * ts; v.ny = ts; v.nz = tc;
                }
            }
            if (L.extrude > 0.5f && slices > 0 && !tilted) {   // thickness (TheSplitScreenGuy 2026-12-05): darker copies behind, far first
                for (int s = slices; s >= 1; s--) {
                    const float dz = L.extrude * float(s) / float(slices);
                    const float b = L.extrudeShade * (1.f - 0.3f * float(s) / float(slices));
                    auto sh = [&](int sft) { return uint32_t(std::lround(float((L.rgb >> sft) & 0xFF) * b)) << sft; };
                    const uint32_t scol = L.alpha << 24 | sh(16) | sh(8) | sh(0);
                    Vtx cs[4] = {c[0], c[1], c[2], c[3]};
                    for (Vtx& v : cs) { v.z -= dz; v.col = scol; v.pad = kNoMoveLight | kNoShadow; HazeVtx(v); }
                    Quad(o, n, cs, L.tex);
                }
            }
            if (L.streak > 0.01f && !turn && !tilted) {   // (a trigger's "streak": rows of ~2 picture texels, each shifted
                                                          //  and stretched sideways; new offsets every 50 ms; some rows dropped)
                const int rowsTx = std::max(1, cell ? int(cell->h) : int(L.hTex)), step = std::max(2, rowsTx / 160);
                const uint32_t tb = uint32_t(NowMs() / 50.0), seed = uint32_t(u0 * 65536.f) * 7919u + uint32_t(v0 * 65536.f);
                const float mx = (x0 + x1) * 0.5f, hw = (x1 - x0) * 0.5f;
                for (int py = 0; py < rowsTx; py += step) {
                    uint32_t hs = uint32_t(py) * 2654435761u ^ tb * 40503u ^ seed;
                    hs ^= hs >> 13; hs *= 0x5bd1e995u; hs ^= hs >> 15;
                    const float r = float(hs & 0xFFFF) / 65535.f, r2 = float((hs >> 16) & 0xFFFF) / 65535.f;
                    if (r2 < L.streak * 0.45f) continue;   // dropped row
                    const float f0 = float(py) / float(rowsTx), f1 = float(std::min(rowsTx, py + step)) / float(rowsTx);
                    const float off = (r * 2.f - 1.f) * L.streak * hw * 0.5f, st = 1.f + L.streak * 0.8f * r2;
                    const float ya = y1 - (y1 - y0) * f0, yz = y1 - (y1 - y0) * f1;
                    if (yz < yLo && ya <= yLo) continue;
                    const float va2 = va + (vb - va) * f0, vz2 = va + (vb - va) * f1;
                    Vtx sq[4] = {{mx + off - hw * st, ya, z, 0, 0, 1, ua, va2, col, 0}, {mx + off - hw * st, yz, z, 0, 0, 1, ua, vz2, col, 0},
                                 {mx + off + hw * st, ya, z, 0, 0, 1, ub, va2, col, 0}, {mx + off + hw * st, yz, z, 0, 0, 1, ub, vz2, col, 0}};
                    for (Vtx& v : sq) { v.pad = L.mark; HazeVtx(v); }
                    Quad(o, n, sq, L.tex);
                }
                continue;
            }
            for (Vtx& v : c) { v.pad = L.mark; HazeVtx(v); }
            if (L.fxLight) {   // cells of ~64 units, at most ~1500 for the whole layer (a small repeated picture has many copies)
                const float cw = std::max(64.f, std::sqrt((x1 - x0) * (y1 - yLo) * float(copies) / 1500.f));
                const int gx = std::max(1, std::min(24, int(std::ceil((x1 - x0) / cw))));
                const int gy = std::max(1, std::min(24, int(std::ceil((y1 - yLo) / cw))));
                if (gx * gy == 1) Quad(o, n, c, L.tex); else GridQuad(o, n, c, L.tex, gx, gy);
            } else {
                Quad(o, n, c, L.tex);
            }
            if (L.normals && !tilted && !gpuab::Off(gpuab::kNoRelief)) EmitNormals(L, c, turn ? ca : 1.f, turn ? sa : 0.f, copies, nacc);
        }
    }
    if (L.additive) StateE(o, n, 1, 0x32);
    if (L.normals) FlushNormals(o, n, L, nacc);
}
void EmitFloor(std::vector<uint8_t>& o, int& n, const DrawStage& d, float p00) {
    if (d.floorStyle == 0 || !d.floorTex) return;
    const uint32_t col = d.floorImage ? 0xFFFFFFFFu : 0xFF000000u | d.floorColor;
    float zFar = -3000.f;
    // (to the farthest layer, but no farther than -30 as before the deeper limit: a -100 layer would make ~10x the tiles)
    for (const DrawLayer& L : d.back) zFar = std::min(zFar, LayerZ(std::max(L.depth, -30.f)));
    if (d.floorFar < 0.f) zFar = LayerZ(d.floorFar);   // its own far edge
    const float halfView = 1400.f + 1.2f * (kCamDist - zFar) / std::max(0.2f, p00);
    if (d.floorStyle == 1) {   // perspective: tiles on y = 0 from the farthest layer to in front of the camera
        const float tile = d.floorImage ? d.tile : 2048.f, zNear = 768.f;
        for (float z0 = zFar; z0 < zNear; z0 += tile)
            for (float x0 = -std::ceil(halfView / tile) * tile; x0 < halfView; x0 += tile) {   // fixed grid: no swimming
                const float z1 = std::min(z0 + tile, zNear), x1 = x0 + tile;
                const float vz = d.floorImage ? d.fv1 * (z1 - z0) / tile : 0.f;
                const float a = d.fu0, b = d.fu0 + d.fu1, p = d.fv0, q = d.fv0 + vz;
                Vtx c[4] = {{x0, 0, z0, 0, 1, 0, a, p, col, 0}, {x0, 0, z1, 0, 1, 0, a, q, col, 0},
                            {x1, 0, z0, 0, 1, 0, b, p, col, 0}, {x1, 0, z1, 0, 1, 0, b, q, col, 0}};
                for (Vtx& v : c) HazeVtx(v);
                Quad(o, n, c, d.floorTex);
            }
    } else {   // flat: a ground strip standing just behind the fighters, its top at the floor line
        const float z = -2.f, upt = kUnitsPerTexel;
        const float w = d.floorImage ? d.fwTex * upt : 4096.f, h = d.floorImage ? d.fhTex * upt : 1400.f;
        for (float x0 = -std::ceil(halfView / w) * w; x0 < halfView; x0 += w) {
            const float a = d.fu0, b = d.fu0 + d.fu1, p = d.fv0, q = d.fv0 + d.fv1;
            Vtx c[4] = {{x0, 0, z, 0, 0, 1, a, p, col, 0}, {x0, -h, z, 0, 0, 1, a, q, col, 0},
                        {x0 + w, 0, z, 0, 0, 1, b, p, col, 0}, {x0 + w, -h, z, 0, 0, 1, b, q, col, 0}};
            Quad(o, n, c, d.floorTex);
        }
    }
}

// d[9] = 0 too: a zoomed perspective projection can have d[0] near 1 (Hero Clash: the whole stage then read as flat HUD and the base stage drew through, TheSplitScreenGuy 2026-12-05)
bool FlatProj(const float* d) { return d[0] > 0.99f && d[0] < 1.01f && fabsf(d[9]) < 1e-3f; }
// The stage's own drawings: everything 3D before the first flat block, and the stage textures (C10..C3F) in the
// 3D block after the health bars - not the shadows (C67). (C10 / C12 in there = the Clock Tower's castle / shades.)
// Any later 3D block too (phase 4+): some frames bring an extra flat / 3D switch (effects, super jumps) that pushes
// the stage scenery past phase 2, and it then drew through as the base stage flashing in (TheSplitScreenGuy 2026-12-05).
bool StageDraw(uint32_t kind, uint32_t tex, int phase) {
    if (kind < 0x2000 || kind > 0x2003) return false;
    if (phase == 0) return true;
    if (phase == 1 || phase == 3) return false;   // flat blocks: HUD / sprites
    return tex >= 0xC10 && tex <= 0xC3F;
}
bool SpriteTile(uint32_t kind, uint32_t tex) { return kind == 0x4000 && tex >= 0x10 && tex < 0xF80; }

}  // namespace

void SetDir(const std::wstring& gameDir) { g_gameDir = gameDir; }
void SetLog(void (*log)(const char*)) { g_log = log; videolayer::SetLog(log); }
namespace { void CueFor(const std::string& id); }
void SetMatchStage(const std::string& id, bool gameThread) {
    if (gameThread || id.empty()) CueFor(id);
    AcquireSRWLockExclusive(&g_cfgLock);
    bool changed = g_match != id;
    g_match = id;
    ReleaseSRWLockExclusive(&g_cfgLock);
    if (changed) { InterlockedIncrement(&g_gen); Logf("customstage: match stage = \"%s\"", id.c_str()); }
}
std::string MatchStage() {
    AcquireSRWLockShared(&g_cfgLock);
    std::string a = g_match;
    ReleaseSRWLockShared(&g_cfgLock);
    return a;
}

// ---- the selector's list (read in the background: names, bases, thumbnails) ---------------------------------
namespace {
std::vector<Entry> g_list;                 // game thread
// The match stage's "musicSync" for the music (only its own song follows the round clock).
void CueFor(const std::string& id) {
    if (!id.empty()) for (const Entry& e : g_list) if (e.id == id && e.cueLoop > 0.f && !e.music.empty()) { music::SetCue(e.music, e.cueStart, e.cueLoop); return; }
    music::SetCue("", 0, 0);
}
int g_listGen = 0;
std::vector<Entry>* volatile g_listDone = nullptr;
volatile LONG g_listing = 0;
// What the last published list was read from (TheSplitScreenGuy 2026-12-19: the selector must be complete the moment it opens).
// The list is read at MvC2's start and at every party select's start (party.cpp / vsel.cpp), and again when the
// selector opens; a read that finds the same folders, stage.json texts and thumbnail files (size + time) publishes
// nothing, so the selector's pictures are not rebuilt and nothing is decoded again (the slow part on the Deck's SD card).
uint64_t g_listSig = 0;            // list thread only (one at a time: g_listing)
bool g_listSigSet = false;
DWORD WINAPI ListThread(void*) {
    const DWORD t0 = GetTickCount();
    const std::wstring root = StagesDir();
    // 1. the folders and their stage.json texts, and the signature of everything the list is made from
    std::vector<std::pair<std::wstring, std::string>> dirs;
    uint64_t sig = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t n) { for (size_t i = 0; i < n; i++) { sig ^= static_cast<const uint8_t*>(p)[i]; sig *= 1099511628211ull; } };
    {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((root + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
                std::wstring w = fd.cFileName;
                std::string text;
                if (!ReadFileAll(root + L"\\" + w + L"\\stage.json", &text)) continue;
                mix(w.data(), w.size() * sizeof(wchar_t)); mix(text.data(), text.size());
                std::vector<std::wstring> tns = {L"\\thumb.png", L"\\thumb_plat.png", L"\\thumb_noplat.png"};
                if (text.find("floorBreak") != std::string::npos) for (int q = 2; q <= 11; q++) for (const wchar_t* sfx : {L"", L"_plat", L"_noplat"}) tns.push_back(L"\\thumb_floor" + std::to_wstring(q) + sfx + L".png");
                for (const std::wstring& tn : tns) {
                    WIN32_FILE_ATTRIBUTE_DATA fa = {};
                    if (GetFileAttributesExW((root + L"\\" + w + tn).c_str(), GetFileExInfoStandard, &fa)) {
                        mix(&fa.nFileSizeLow, sizeof(fa.nFileSizeLow)); mix(&fa.ftLastWriteTime, sizeof(fa.ftLastWriteTime));
                    } else {
                        const uint32_t none = 0xFFFFFFFFu; mix(&none, sizeof(none));
                    }
                }
                dirs.emplace_back(std::move(w), std::move(text));
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    if (g_listSigSet && sig == g_listSig) {   // nothing changed since the list in use was read
        InterlockedExchange(&g_listing, 0);
        return 0;
    }
    auto* out = new std::vector<Entry>();
    HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* f = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    {
        for (auto& dt : dirs) {
            const std::wstring& w = dt.first;
            std::string id(w.begin(), w.end());
            const std::string& text = dt.second;
            StageDef def;
            if (!ValidId(id) || !ParseStage(text, &def)) continue;
            if (def.disabled) continue;   // switched off in the editor: not on the selector
            Entry e;
            e.id = id; e.name = def.name.empty() ? id : def.name; e.base = def.base; e.music = def.music; e.plays = def.plays; e.tabs = def.tabs; e.maxWidth = def.maxWidth; e.minWidth = def.minWidth; e.spawnFloor = def.spawnFloor; e.stageWidth = def.stageWidth; e.stageCenter = def.stageCenter; e.spawns = def.spawns; e.noFloor = def.noFloor; e.noArcade = def.noArcade; e.platAlways = def.platAlways; e.cueStart = def.cueStart; e.cueLoop = def.cueLoop; e.camRise = def.camRise;
            e.floors = def.fbOn; e.cycle = def.cycle; e.cycleList = def.cycleList;
            e.traits = drset::StageTraits(id, text);   // (Danger Room filters)
            e.floorN = def.fbOn && !def.cycle ? def.fbFloors + 1 : 1;
            if (e.floorN > 1) { e.floorThumb.resize(size_t(e.floorN)); e.floorThumbOn.resize(size_t(e.floorN)); e.floorThumbOff.resize(size_t(e.floorN)); }
            // thumbnail: scaled to 256 x 144, then converted to R,G,B,A bytes LAST (TheSplitScreenGuy 2026-12-05: the custom
            // thumbnails showed blue - the Fant scaler works in its own 32bpp BGRA, so the RGBA conversion done
            // before it was undone and red / blue came out swapped)
            // thumb_plat.png / thumb_noplat.png (2026-12-17): the stage with / without its platform layers, for Hero Clash with PLATFORMS ON / OFF
            // (stageui CustomAtlas); written by the editor for stages that have platforms
            // thumb_floor<n>.png (2026-12-21): floor n of a floor-break stage, for the selector's floor panel (the editor draws them)
            for (int tn = 0; tn < 3 + 3 * (std::max)(0, e.floorN - 1); tn++) {
            const int fl = tn >= 3 ? (tn - 3) / 3 + 1 : 0, fv = tn >= 3 ? (tn - 3) % 3 : 0;   // (floor index, 0 plain / 1 _plat / 2 _noplat)
            std::vector<uint32_t>& thumb = tn >= 3 ? (fv == 2 ? e.floorThumbOff : fv ? e.floorThumbOn : e.floorThumb)[size_t(fl)] : tn == 2 ? e.thumbOff : tn ? e.thumbOn : e.thumb;
            wchar_t fn[40];
            if (tn >= 3) swprintf_s(fn, L"\\thumb_floor%d%s.png", fl + 1, fv == 2 ? L"_noplat" : fv ? L"_plat" : L"");
            else wcscpy_s(fn, tn == 2 ? L"\\thumb_noplat.png" : tn ? L"\\thumb_plat.png" : L"\\thumb.png");
            IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICFormatConverter* cv = nullptr; IWICBitmapScaler* sc = nullptr;
            if (f && SUCCEEDED(f->CreateDecoderFromFilename((root + L"\\" + w + fn).c_str(), nullptr, GENERIC_READ,
                                                            WICDecodeMetadataCacheOnDemand, &dec)) &&
                SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(f->CreateBitmapScaler(&sc)) &&
                SUCCEEDED(sc->Initialize(fr, 256, 144, WICBitmapInterpolationModeFant)) && SUCCEEDED(f->CreateFormatConverter(&cv)) &&
                SUCCEEDED(cv->Initialize(sc, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
                thumb.resize(256 * 144);
                if (FAILED(cv->CopyPixels(nullptr, 256 * 4, 256 * 144 * 4, reinterpret_cast<BYTE*>(thumb.data())))) thumb.clear();
            }
            if (sc) sc->Release();
            if (cv) cv->Release();
            if (fr) fr->Release();
            if (dec) dec->Release();
            }
            out->push_back(std::move(e));
        }
    }
    std::sort(out->begin(), out->end(), [](const Entry& a, const Entry& b) { return _stricmp(a.name.c_str(), b.name.c_str()) < 0; });
    if (f) f->Release();
    if (SUCCEEDED(co)) CoUninitialize();
    g_listSig = sig; g_listSigSet = true;
    Logf("customstage: stage list read in the background: %zu stages in %lu ms", out->size(), GetTickCount() - t0);
    // (a list nobody took yet is replaced: the newer read wins)
    if (auto* old = static_cast<std::vector<Entry>*>(InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&g_listDone), out))) delete old;
    InterlockedExchange(&g_listing, 0);
    return 0;
}
void TakeList() {
    if (auto* L = static_cast<std::vector<Entry>*>(InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&g_listDone), nullptr))) {
        g_list = std::move(*L);
        delete L;
        g_listGen++;
        Logf("customstage: %zu custom stages listed", g_list.size());
    }
}
// The MvC2 stages' "plays" settings (party_stages\plays.ini [plays] "07"=2). Read on the game thread when the
// selector opens (RefreshList) and when the editor changes one.
volatile LONG g_builtinPlays[0x20] = {};
std::wstring PlaysIni() { return g_gameDir + L"\\party_stages\\plays.ini"; }
void LoadBuiltinPlays() {
    for (int id = 0; id < 0x20; id++) {
        wchar_t k[4];
        swprintf_s(k, L"%02X", id);
        int v = int(GetPrivateProfileIntW(L"plays", k, 0, PlaysIni().c_str()));
        InterlockedExchange(&g_builtinPlays[id], v >= kPlaysBoth && v <= kPlaysHidden ? v : kPlaysBoth);
    }
}
}  // namespace

float GfxRed() { return std::max(0.f, std::min(1.f, g_fxf.gfxRed)); }   // (the rebuilt Final Stage's red cave, 2026-12-26)
float GfxScale() { return std::max(0.f, std::min(1.f, g_fxf.gfxAmt)); }   // (the "gfx" trigger effects: BuildFx)

int BuiltinPlays(int stageId) { return stageId >= 0 && stageId < 0x20 ? int(g_builtinPlays[stageId]) : kPlaysBoth; }

void RefreshList() {
    LoadBuiltinPlays();
    TakeList();
    if (g_listing) return;
    InterlockedExchange(&g_listing, 1);
    HANDLE t = CreateThread(nullptr, 0, ListThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t); else InterlockedExchange(&g_listing, 0);
}
const std::vector<Entry>& List() { TakeList(); return g_list; }
int ListGen() { TakeList(); return g_listGen; }
std::string MatchMusic() {
    std::string id = MatchStage();
    if (id.empty()) return "";
    for (const Entry& e : g_list) if (e.id == id) return e.music;
    return "";
}
bool LiveLimits(float* mw, float* sw, float* sc, float* nw, bool* rise) {
    if (!g_liveSet || MatchStage().empty()) return false;
    *mw = g_liveMaxW; *sw = g_liveStageW; if (sc) *sc = g_liveStageC; if (nw) *nw = g_liveMinW; if (rise) *rise = g_liveRise;
    return true;
}
std::string ShownStage();   // the match stage, in the Danger Room the one it shows now
void HoloFloorShow(float y, const float* spans, int n, float leftMs) {
    n = n < 0 ? 0 : n > 32 ? 32 : n;
    g_hf.y = y; g_hf.left = leftMs;
    if (n) memcpy(g_hf.span, spans, sizeof(float) * 2 * size_t(n));
    InterlockedExchange(&g_hf.n, n);
}
float MatchStageWidth() {
    std::string id = ShownStage();
    if (id.empty()) return 0.f;
    for (const Entry& e : g_list) if (e.id == id) return e.stageWidth;
    return 0.f;
}
// The floor the heroes are on, or fall to (1 = the first; PublishPlatforms, ResetRound).
int g_pubFloor[4] = {1, 1, 1, 1};
int MatchSpawnsOf(float* xy, int max, int floor) {
    std::string id = ShownStage();
    if (id.empty()) return 0;
    for (const Entry& e : g_list) if (e.id == id) {
        // points with a floor of their own count there only, the others then on floor 1; no floors given: all of them everywhere
        bool any = false; int n = 0;
        for (uint8_t f : e.spawnFloor) any |= f != 0;
        for (size_t k = 0; 2 * k + 1 < e.spawns.size() && n < max; k++) {
            if (any && (k < e.spawnFloor.size() && e.spawnFloor[k] ? int(e.spawnFloor[k]) : 1) != floor) continue;
            xy[2 * n] = e.spawns[2 * k]; xy[2 * n + 1] = e.spawns[2 * k + 1]; n++;
        }
        return n;
    }
    return 0;
}
int MatchSpawns(float* xy, int max) { return MatchSpawnsOf(xy, max, g_pubFloor[t_key & 3]); }
float MatchStageCenter() {
    std::string id = ShownStage();
    if (id.empty()) return 0.f;
    for (const Entry& e : g_list) if (e.id == id) return e.stageCenter;
    return 0.f;
}
bool MatchCameraRise() {
    std::string id = ShownStage();
    if (!id.empty()) for (const Entry& e : g_list) if (e.id == id) return e.camRise;
    return false;
}
float MatchMinWidth() {
    std::string id = ShownStage();
    if (id.empty()) return 0.f;
    for (const Entry& e : g_list) if (e.id == id) return e.minWidth;
    return 0.f;
}
float MatchMaxWidth() {
    std::string id = ShownStage();
    if (id.empty()) return 0.f;
    for (const Entry& e : g_list) if (e.id == id) return e.maxWidth;
    return 0.f;
}
std::string MatchStageName() {
    std::string id = MatchStage();
    if (id.empty()) return "";
    for (const Entry& e : g_list) if (e.id == id) return e.name;
    return id;
}

namespace {
bool ReadStage(int* stage, int* hyp) {   // (no C++ objects here: __try)
    __try {
        uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (!st) return false;
        *stage = *reinterpret_cast<uint8_t*>(st + 0x6D04);
        *hyp = *reinterpret_cast<uint8_t*>(st + kHyperFlag);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool RewriteInner(const DrawStage* d, const uint8_t* buf, int bytes, int count, std::vector<uint8_t>& out,
                  int& outBytes, int& outCount);

// The round as the triggers see it (found 2026-12-07 by dumping the state block while the timer counted down):
// S+0x32540 = the round timer (99 down), S+0x32541 = its fraction (counts down; moves only while the fight runs), each
// character's health at rec+0x578 (rec = S+0x3DB8 + (side + k*2) x 0x738), S+0x3D50 = a hyper background is up.
struct Signals { int timer, frac, hyp, land; int hp[6]; int ch[6]; };
bool ReadSignals(Signals* s) {   // (no C++ objects here: __try)
    __try {
        const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (!st) return false;
        s->timer = *reinterpret_cast<uint8_t*>(st + 0x32540);
        s->frac = *reinterpret_cast<uint8_t*>(st + 0x32541);
        s->hyp = *reinterpret_cast<uint8_t*>(st + kHyperFlag);
        s->land = *reinterpret_cast<uint8_t*>(st + 0x32533);
        for (int i = 0; i < 6; i++) s->hp[i] = *reinterpret_cast<uint16_t*>(st + 0x3DB8 + size_t(i) * 0x738 + 0x578);
        for (int i = 0; i < 6; i++) s->ch[i] = *reinterpret_cast<uint8_t*>(st + 0x3DB8 + size_t(i) * 0x738 + 0x001);   // (character id; record i is side i & 1)
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// Game thread: the round's state for the triggers, and the lights as their effects have them.
struct TrigRun {
    const DrawStage* d = nullptr;
    LONG serial = 0;                 // g_stageSerial it belongs to
    bool armed = true;               // a round is coming: its start = the timer's fraction first moving
    double roundMs = -1;             // NowMs at the fight's start (-1: not started)
    int minTimer = 999, startTimer = 99, lastFrac = -1, lastHyper = 0, kos = 0, hypers = 0;
    bool ended = false;              // "end": the round has been decided (fired once)
    int hp[6] = {}, hp0[6] = {};   // health now / at the fight's start
    float fight = 0.f;             // how far the fight is (0..1, "fight": only goes up)
    double nextRand[kMaxTrig] = {};
    int nearHyp[kMaxTrig] = {};   // "hyper" + "near": the hyper count it last fired on (once per hyper)
    std::map<int, double> played;          // one-shot sounds: (trigger x 32 + effect) -> the fire time it played for
    float lastCam = 0.f; bool camValid = false;   // "camera": the camera x last frame
} g_runs[kKeys];
TrigRun& Run() { return g_runs[t_key]; }
std::vector<stagelight::Light> g_lit;   // the lights last handed to stagelight (trigger effects on them)
bool g_litOn = false;
const DrawStage* g_applied = nullptr;   // the stage whose lighting override is in force (TakeSnapshot)
// When each fighter last went down (+0x05 = 3 on the floor: "atLanding" picks the latest). Game thread, every frame.
void TrackLying(double now) {
    bool (&was)[6] = Cell().lieWas;
    __try {
        const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        for (int k = 0; st && k < 6; k++) {
            const uintptr_t r = st + 0x3DB8 + size_t(k) * 0x738;
            const bool lie = *reinterpret_cast<uint8_t*>(r) && *reinterpret_cast<uint8_t*>(r + 5) == 3 && *reinterpret_cast<float*>(r + 0x54) < 1.f;
            if (lie && !was[k]) Cell().lieAt[k] = now;
            was[k] = lie;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
// The x of the fighter on the floor who went down last (world units), 1e9 = none.
float LandingX() {
    int best = -1; float x = 1e9f;
    __try {
        const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        for (int k = 0; st && k < 6; k++) {
            const uintptr_t r = st + 0x3DB8 + size_t(k) * 0x738;
            if (!*reinterpret_cast<uint8_t*>(r)) continue;
            const float fx = *reinterpret_cast<float*>(r + 0x50), fy = *reinterpret_cast<float*>(r + 0x54);
            if (fy < 1.f && fx > -1e5f && fx < 1e5f && (best < 0 || Cell().lieAt[k] > Cell().lieAt[best])) { best = k; x = fx; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 1e9f; }
    return x;
}
// A "near" trigger's spot: its x, or with "layer" that layer's x now (its keys, on its animation's clock) + x
float NearX(const DrawStage& d, const TrigDef& t) {
    if (t.nearSrc < 0) return t.nearX;
    const DrawLayer* L = nullptr;
    for (const DrawLayer& o : d.back) if (o.src == t.nearSrc) { L = &o; break; }
    if (!L) for (const DrawLayer& o : d.front) if (o.src == t.nearSrc) { L = &o; break; }
    if (!L) return t.nearX;
    float x = L->x;
    if (!L->pose.keys.empty()) {
        double tk = std::max(0.0, NowMs() - AnimStart(*L)) / 1000.0;
        if (L->once) tk = std::min(tk, double(L->pose.keys.back().t) - 1e-4);
        float v[9]; SampleKeys(L->pose, tk, v); x = v[0];
    }
    return x + t.nearX;
}
// Any fighter in play within r of x (world units)? ("hyper" + "near" triggers)
bool FighterNear(float x, float r) {
    __try {
        const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        for (int k = 0; st && k < 6; k++) {
            const uintptr_t rec = st + 0x3DB8 + size_t(k) * 0x738;
            if (!*reinterpret_cast<uint8_t*>(rec)) continue;
            const float fx = *reinterpret_cast<float*>(rec + 0x50);
            if (fx > -1e5f && fx < 1e5f && std::fabs(fx - x) <= r) return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
void FireTrig(const DrawStage& d, int i, double at, const char* why) {
    Cell().fire[i] = at;
    Cell().fireX[i] = 1e9f;
    if (!strcmp(why, "knockdown")) Cell().fireX[i] = LandingX();   // ("atLanding" layers come up under that fighter)
    const TrigDef& t = d.trig[size_t(i)];
    Logf("customstage: trigger %d \"%s\" fired (%s)", i + 1, t.name.c_str(), why);
    if (t.when == 1 || (t.when == 5 && !t.every)) music::NoteCue(t.name.c_str());
    if (t.pick.empty()) return;
    // "pick": a random member of that group, never the member fired last (the arcade's Danger Room never "changes" to
    // the scene it shows); right after a round's re-arm nothing has fired, so any member
    int last = -1, cand[kMaxTrig], n = 0;
    for (size_t q = 0; q < d.trig.size(); q++)
        if (d.trig[q].group == t.pick && int(q) != i && Cell().fire[q] >= 0 && (last < 0 || Cell().fire[q] > Cell().fire[size_t(last)])) last = int(q);
    for (size_t q = 0; q < d.trig.size() && n < kMaxTrig; q++)
        if (d.trig[q].group == t.pick && int(q) != i && int(q) != last) cand[n++] = int(q);
    if (n == 0) { Logf("customstage: trigger \"%s\": no other member of group \"%s\" to pick", t.name.c_str(), t.pick.c_str()); return; }
    const int j = cand[rand() % n];
    if (d.trig[size_t(j)].pick.empty()) FireTrig(d, j, at, "picked");
    else { Cell().fire[j] = at; Logf("customstage: trigger %d \"%s\" fired (picked)", j + 1, d.trig[size_t(j)].name.c_str()); }
}
// Floor n (1 = the first) has no ground: "noFloor", with a breaking floor only from "noFloorFrom" on. Hero Clash only.
bool VoidFloor(const DrawStage& d, int n) {
    return d.noFloor && (!d.fbOn || (d.noFloorFrom > 0 && n >= d.noFloorFrom)) && selgame::HeroClash() && !selgame::ArcadeLaunch();
}
// The breaking floor's round state (game thread; Cell().fbFloor / Cell().fbFalling / Cell().fbYp for the draw thread).
struct FloorRun {
    int hits = 0; double lastHit = -1e9; bool pending = false; double pendingAt = 0, fallAt = 0, landAt = 0; bool lastLand = false;   // landAt: no fall (below): when "Floor landed" comes
    uint32_t stood = 0;   // heroes (bits) that were on the floor during this fall (ReadFall)
    float deck = 0.f;     // the fall goes to a floor without ground ("noFloorFrom"): its boxes' height, else 0
    int floor = 0; bool falling = false, settle = false; float yp = 0.f, lift = 1.f;   // now (RunFloorBreakNow); settle: the camera's ease to the floor
    LONG pubFloor = 0, pubFalling = 0; float pubYp = 0.f, pubLift = 1.f;       // what the draw thread gets next frame
} g_fbrs[kKeys];
FloorRun& Fbr() { return g_fbrs[t_key]; }
// Danger Room START FLOOR row (TheSplitScreenGuy 2026-12-21): -1 not a Danger Room choice, 0 floor 1, 1 a random floor of a
// floor-break stage. The skipped floors are passed at once (the stage's drop applied, as after a landing), their break /
// landing triggers are not fired (no debris or sounds at the start); the breaks below work as usual.
volatile LONG g_drFloorMode = -1;
// A match that starts on a lower floor (Danger Room START FLOOR, the stage selector's floor panel): the skipped floors' crack /
// break / landing triggers count as fired long ago, in their order (TheSplitScreenGuy 2026-12-21: stages swap scenery in them - a
// road hole, railings, rapids, lights, haze). Their lasting effects (hold -1) are on from the start; the short ones (shake,
// flash, debris, sounds: none for a fire long past) are over. Their "after" chains follow by themselves, also in the past.
int TrigByName(const DrawStage& d, const std::string& nm);
void PreFireSkipped(const DrawStage& d, int floors) {
    const double now = NowMs();
    double at = (std::max)(1.0, now - 600000.0);
    int n = 0;
    char nm[48];
    for (int k = 1; k <= floors; k++) {
        auto mark = [&]() {
            const int i = TrigByName(d, nm);
            if (i >= 0 && Cell().fire[i] < 0) { Cell().fire[i] = at; at += 1.0; n++; }
        };
        for (int h = 1; h <= 30; h++) { snprintf(nm, sizeof(nm), "Floor crack %d-%d", k, h); mark(); }
        snprintf(nm, sizeof(nm), "Floor break %d", k); mark();
        snprintf(nm, sizeof(nm), "Floor landed %d", k + 1); mark();
    }
    Logf("customstage: start on floor %d: %d trigger(s) of the floors above counted as fired", floors + 1, n);
}
void FloorReset() {
    Cell().fbForce = 0;
    if (Cell().fbFalling || Fbr().falling) PartySetFallCam(0.f);
    Fbr() = FloorRun();
    Cell().fbFloor = 0; Cell().fbFalling = 0; Cell().fbYp = 0.f;
    const DrawStage* d = Run().d;
    if (g_drFloorMode == 1 && d && d->fbOn && d->fbFloors > 0 && customstage::DangerRoomActive()) {
        static std::mt19937 rng(static_cast<unsigned>(GetTickCount64() * 22695477ull));
        const int f = int(rng() % unsigned(d->fbFloors + 1));
        Fbr().floor = f; Fbr().pubFloor = f; Cell().fbFloor = f;
        Fbr().lastHit = NowMs() + 1000.0;
        Logf("customstage: Danger Room start floor %d of %d (random)", f + 1, d->fbFloors + 1);
        if (f > 0) PreFireSkipped(*d, f);
        return;
    }
    // the stage selector's floor panel (TheSplitScreenGuy 2026-12-21: pick the floor a match starts on; not remembered per
    // stage): the same as above, for the stage it was picked for only
    const LONG pick = g_startFloor;
    if (pick > 0 && d && d->fbOn && !customstage::DangerRoomActive()) {
        AcquireSRWLockShared(&g_cfgLock);
        const bool same = g_startFloorId == g_match && g_match == d->id;
        ReleaseSRWLockShared(&g_cfgLock);
        if (same) {
            const int f = (std::min)(int(pick), d->fbFloors);
            Fbr().floor = f; Fbr().pubFloor = f; Cell().fbFloor = f;
            Fbr().lastHit = NowMs() + 1000.0;
            Logf("customstage: start floor %d of %d (stage selector)", f + 1, d->fbFloors + 1);
            PreFireSkipped(*d, f);
        }
    }
}
// The heroes for the floor: the lowest living one's y (the camera follows it down; the ones above catch up - TheSplitScreenGuy 2026-12-13), and whether one lies on the floor (+0x05 = 3: hit, y 0).
// (TheSplitScreenGuy 2026-12-23, Mutant Hunting: "it snapped to the next floor") stood: heroes seen on the floor since the break -
// one the game held on the ground (hit, thrown) and that then jumps is not falling: the camera must not drop to it.
bool ReadFall(float* maxY, bool* lying, int* ground = nullptr, uint32_t* stood = nullptr, bool deck = false) {   // (deck: heights above the box under each)
    __try {
        const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (!st) return false;
        *maxY = 1e9f; *lying = false; if (ground) *ground = 0;
        // (2026-12-17: a throw or a hyper's freeze counts as "lying" too - the break waits for it (up to "wait"): every
        // other grounded hero's move is ended at the lift (PartyFloorLift), those two are left alone)
        if (*reinterpret_cast<uint8_t*>(st + 0x324E6)) *lying = true;
        for (int i = 0; i < 6; i++) {
            const uintptr_t r = st + 0x3DB8 + size_t(i) * 0x738;
            if (!*reinterpret_cast<uint8_t*>(r) || *reinterpret_cast<uint16_t*>(r + 0x578) == 0) continue;
            float y = *reinterpret_cast<float*>(r + 0x54);
            if (deck) y -= PartyFallGround(*reinterpret_cast<float*>(r + 0x50), y);
            if (stood && y <= 0.5f) *stood |= 1u << i;
            if (y > 0.5f) { if (!stood || !(*stood >> i & 1)) *maxY = std::min(*maxY, y); }   // (in the air: one the game holds on the ground - hit, thrown - is no fall)
            else if (ground) ++*ground;
            const uint8_t s5 = *reinterpret_cast<uint8_t*>(r + 5);
            if (s5 == 3 && y < 1.f) *lying = true;
            if (s5 == 2 || (s5 == 1 && *reinterpret_cast<uint8_t*>(r + 0x280) == 0x1E) || *reinterpret_cast<uint8_t*>(r + 0x310)) *lying = true;
        }
        return true;   // (maxY 1e9: nobody in the air)
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// [debug] fallTrace=1 in party.ini (2026-12-17): every 4th frame of a fall, the camera's height above the floor and each
// hero's y / +0x05 state / +0x06 air / action - to check that every hero falls and the camera follows smoothly.
bool FallTrace() {
    static int on = -1;
    if (on < 0) on = !input::IniPath().empty() && GetPrivateProfileIntW(L"debug", L"fallTrace", 0, input::IniPath().c_str()) != 0;
    return on != 0;
}
void TraceFall(float yp, double ms) {
    static unsigned n = 0;
    if (n++ % 2) return;
    __try {
        const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (!st) return;
        char buf[400];
        int k = snprintf(buf, sizeof(buf), "falltrace %4.0f ms cam %6.1f (game y %.0f look %.0f ph %u) |", ms, yp, *reinterpret_cast<float*>(st + 0x6918),
                         *reinterpret_cast<float*>(st + 0x6960), *reinterpret_cast<uint8_t*>(st + 0x324E0));
        for (int i = 0; i < 6 && k < int(sizeof(buf)) - 40; i++) {
            const uintptr_t r = st + 0x3DB8 + size_t(i) * 0x738;
            if (!*reinterpret_cast<uint8_t*>(r)) continue;
            k += snprintf(buf + k, sizeof(buf) - size_t(k), " %d:%.0f s%u a%u x%02X g%u.%u", i, *reinterpret_cast<float*>(r + 0x54),
                          *reinterpret_cast<uint8_t*>(r + 5), *reinterpret_cast<uint8_t*>(r + 6), *reinterpret_cast<uint8_t*>(r + 0x280),
                          *reinterpret_cast<uint8_t*>(r + 0x1A1), *reinterpret_cast<uint8_t*>(r + 0x1A0));
        }
        Logf("%s", buf);
        if (ms < 400.0) {   // (the camera block S+0x6900..0x6A60, to find what holds a regular match's camera down)
            char cb[1400]; int q = snprintf(cb, sizeof(cb), "fallcam %4.0f ms:", ms);
            for (uintptr_t o = 0x6900; o < 0x6A60 && q < int(sizeof(cb)) - 24; o += 4) {
                const float v = *reinterpret_cast<float*>(st + o);
                if (v == v && fabsf(v) > 0.5f && fabsf(v) < 100000.f) q += snprintf(cb + q, sizeof(cb) - size_t(q), " %X=%.0f", unsigned(o), v);
            }
            Logf("%s", cb);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
void TraceJump() {
        __try {
            const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
            static unsigned jn = 0, jl = 0;
            if (st && jn++ % 2 == 0 && jl < 600) {
                for (int i = 0; i < 2; i++) {
                    const uintptr_t r = st + 0x3DB8 + size_t(i) * 0x738;
                    const float y = *reinterpret_cast<float*>(r + 0x54);
                    if (!*reinterpret_cast<uint8_t*>(r) || y < 0.5f) continue;
                    jl++;
                    Logf("jumptrace rec%d ch %02X y %.0f vy %.2f s%u a%u x%02X grp %u anim %u", i, *reinterpret_cast<uint8_t*>(r + 1), y,
                         *reinterpret_cast<float*>(r + 0x7C), *reinterpret_cast<uint8_t*>(r + 5), *reinterpret_cast<uint8_t*>(r + 6),
                         *reinterpret_cast<uint8_t*>(r + 0x280), *reinterpret_cast<uint8_t*>(r + 0x1A1), *reinterpret_cast<uint8_t*>(r + 0x1A0));
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
}
int TrigByName(const DrawStage& d, const std::string& nm) {
    for (size_t q = 0; q < d.trig.size() && q < size_t(kMaxTrig); q++) if (d.trig[q].name == nm) return int(q);
    return -1;
}
void FireNamed(const DrawStage& d, const std::string& nm, double now) {
    const int i = TrigByName(d, nm);
    if (i >= 0) FireTrig(d, i, now, "floor");
}
// Game thread, every frame of the fight (RunTriggers): count the hard landings, break, follow the fall.
void RunFloorBreakNow(const DrawStage& d, bool land, double now) {
    FloorRun& R = Fbr();
    if (FallTrace() && !R.falling) TraceJump();   // (probe 2026-12-17: which animation a hero's own jump shows on the way down)
    const bool edge = land && !R.lastLand;
    R.lastLand = land;
    char nm[48];
    if (R.falling) {
        float y = 0; bool lying = false;
        int ground = 0; bool air = true;
        if (R.settle) {
            if (R.deck > 0.f) PartyFallDrive(3, 0.f);
            // (TheSplitScreenGuy 2026-12-17: "no instant camera move to the next floor") the fall ended with the camera still above
            // the floor (a hero landed early, the timeout): it eases the rest of the way down, the stage with it
            R.yp = R.yp * 0.75f - 2.f;
            if (R.yp < 0.f) R.yp = 0.f;
        } else {
            PartyFallDrive(2, d.fbGrav);   // (the smooth fall: heroes moved per drawn frame - 2026-12-17)
            // (onto a deck: the camera comes the deck's height further down than the heroes, over the whole fall: no jump at either end)
            if (ReadFall(&y, &lying, &ground, &R.stood, R.deck > 0.f)) { air = y < 1e8f; if (air) R.yp = std::min(R.yp, R.deck > 0.f ? y * R.lift / (R.lift - R.deck) : y); }
        }
        if (FallTrace()) TraceFall(R.yp, now - R.fallAt);
        // landed: nobody in the air any more, the lowest down, or the lowest near the floor and one more on it
        if (!R.settle && R.yp > 0.5f && (!air || (R.yp < 40.f && ground > 0 && now - R.fallAt > 200.0) || now - R.fallAt > 3500.0)) {
            R.settle = true;
            PartyFallDrive(0, 0.f); PartyFallGravity(0.f);
            Logf("customstage: fall ends %.0f above the floor (fall %.0f ms): the camera eases down", R.yp, now - R.fallAt);
        }
        if (R.yp <= 0.5f) {
            R.floor = R.floor + 1; R.falling = 0; R.settle = false; R.yp = 0.f;
            PartySetFallCam(0.f); PartyFallDrive(0, 0.f); PartyFallGravity(0.f);
            R.lastHit = now + 1000.0;   // (the landing from the fall itself is no crack: nothing counts for a second)
            Logf("customstage: floor %d reached (fall %.0f ms)", R.floor + 1, now - R.fallAt);
            snprintf(nm, sizeof(nm), "Floor landed %d", R.floor + 1);
            FireNamed(d, nm, now);
        } else { PartySetFallCam(R.yp); if (!R.settle) PartyFallGravity(d.fbGrav); }
        return;
    }
    if (R.deck > 0.f && R.fallAt > 0 && now - R.fallAt < 9000.0) PartyFallDrive(3, 0.f);   // (who is still in the air)
    if (R.landAt > 0 && now >= R.landAt) {   // (TheSplitScreenGuy 2026-12-16: outside Hero Clash nobody falls, but the landing's effects still play)
        R.landAt = 0;
        snprintf(nm, sizeof(nm), "Floor landed %d", R.floor + 1);
        FireNamed(d, nm, now);
    }
    if (InterlockedExchange(&Cell().fbForce, 0) && !R.pending && R.floor < d.fbFloors) { R.pending = true; R.pendingAt = now; R.hits = 0; }
    if (R.pending) {
        float y = 0; bool lying = false;
        const bool ok = ReadFall(&y, &lying);
        if (ok && (!lying || now - R.pendingAt > d.fbWait * 1000.0)) {
            R.pending = false;
            R.deck = 0.f;
            if (VoidFloor(d, R.floor + 2)) {
                float sp[64]; const int n = customstage::MatchSpawnsOf(sp, 32, R.floor + 2);
                R.deck = 240.f;
                for (int k = 0; k < n; k++) R.deck = k ? std::min(R.deck, sp[2 * k + 1]) : sp[1];
                R.deck = std::max(1.f, R.deck);
                PartyFallDeck(R.deck);
            }
            const float up = d.fbLift + R.deck;
            if (PartyFloorLift(up)) {
                R.lift = up; R.yp = up; R.falling = 1; R.fallAt = now; R.stood = 0;
                PartySetFallCam(up); PartyFallDrive(1, d.fbGrav); PartyFallGravity(d.fbGrav);
                Logf("customstage: the floor breaks (floor %d -> %d): heroes lifted %.0f", R.floor + 1, R.floor + 2, up);
            } else {   // (no fall possible - camera hook refused / online: the next floor at once; regular matches fall too since 2026-12-16)
                R.floor = R.floor + 1;
                R.landAt = now + 120.0;   // (after "Floor break": later triggers win, as with a fall)
                Logf("customstage: the floor breaks (floor %d, no fall: not Hero Clash)", R.floor + 1);
            }
            snprintf(nm, sizeof(nm), "Floor break %d", R.floor + (R.falling ? 1 : 0));
            FireNamed(d, nm, now);
        }
        return;
    }
    if (edge && R.floor < d.fbFloors && now - R.lastHit >= d.fbGap * 1000.0) {
        R.lastHit = now;
        const int need = selgame::HeroClash() ? d.fbHitsClash : d.fbHits;
        const int crackWas = R.hits * d.fbHits / need;   // the stage's crack triggers count to fbHits: spread them over need landings
        R.hits++;
        const int crack = R.hits * d.fbHits / need;
        Logf("customstage: hard landing %d / %d on floor %d", R.hits, need, R.floor + 1);
        if (crack > crackWas) { snprintf(nm, sizeof(nm), "Floor crack %d-%d", R.floor + 1, crack); FireNamed(d, nm, now); }
        if (R.hits >= need) { R.hits = 0; R.pending = true; R.pendingAt = now; }
    }
}
// (the stage's offsets reach the draw thread one game frame late: drawn with the camera of the same frame - floortest.ps1
// showed one frame of the moved stage before the camera's jump)
void RunFloorBreak(const DrawStage& d, bool land, double now) {
    FloorRun& R = Fbr();
    Cell().fbFloor = R.pubFloor; Cell().fbFalling = R.pubFalling; Cell().fbYp = R.pubYp; Cell().fbLiftNow = R.pubLift;
    RunFloorBreakNow(d, land, now);
    R.pubFloor = R.floor; R.pubFalling = R.falling ? 1 : 0; R.pubYp = R.yp; R.pubLift = R.lift;
}
void ResetRound(bool armed) {
    music::RoundReset();
    for (volatile double& f : Cell().fire) f = -1.0;   // (first: FloorReset may mark the skipped floors' triggers fired)
    FloorReset();
    customstage::g_pubFloor[t_key & 3] = int(Cell().fbFloor) + 1;
    Run().armed = armed; Run().roundMs = -1; Run().kos = Run().hypers = 0; Run().fight = 0.f; Run().ended = false;
    for (double& r : Run().nextRand) r = 0;
    for (int& h : Run().nearHyp) h = 0;
}
// Platforms ("platform" layers, 2026-12-13): each one's x span and surface height in the fighters' world (the layer's
// top edge, less "platformTop" picture rows), for party.cpp's per-fighter floor (+0x574). Game thread, every frame.
// 2026-12-16 opt-ins: floorBreak "movePlatforms" (they move up with the floors by drop x "dropRate"; none while the
// fighters fall) and switching ("platformOff" = starts off; a fired trigger's layer effect "solid": true / false from its
// delay on, the last one to start wins).
// "boxesMove": where a layer's boxes are now. `L` is a copy with the fired triggers' play / anim / dx / dy / scale on it (as
// BuildFx, which works for the draw thread); Map takes a point of the layer as placed (world units) to where it is drawn now
// and gives the size factor. The box itself stays level: it follows a turning layer's place, not its angle.
struct BoxMove {
    bool mesh = false; M34 D{}; float z = 0;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0, my = 0, f = 1, ca = 1, sa = 0;
    void Map(float& x, float& y) const {
        if (mesh) {
            const float* a = D.a; const float nx = a[0] * x + a[1] * y + a[2] * z + a[3], ny = a[4] * x + a[5] * y + a[6] * z + a[7];
            x = nx; y = ny; return;
        }
        const float dx = (x - x0) * f, dy = (y - y0) * f - my;   // (a picture turns round its middle, my above its bottom edge)
        x = x1 + dx * ca - dy * sa; y = y1 + my + dx * sa + dy * ca;
    }
};
void TriggerPose(const DrawStage& d, const Fired* fired, int nf, double now, DrawLayer& L) {
    for (int q = 0; q < nf; q++) for (const FxDef& f : d.trig[size_t(fired[q].t)].fx) {
        const double age = now - fired[q].at, t0 = fired[q].at + f.delay;
        if (f.kind != 0 || age < f.delay) continue;
        const float e = Env(f, age), fs = f.has & kFScale ? 1.f + (f.scale - 1.f) * e : 1.f;
        const float fx = f.has & kFDx ? f.dx * kUnitsPerTexel * e : 0.f, fy = f.has & kFDy ? f.dy * kUnitsPerTexel * e : 0.f;
        for (int src : f.srcs) {
            if (src == L.src) {
                if (f.play) L.t0 = t0;
                if (L.atLanding && Cell().fireX[fired[q].t] < 1e8f) L.x += Cell().fireX[fired[q].t];
                if (!f.anim.empty() && L.anims) for (const AnimDef& A : *L.anims)
                    if (A.name == f.anim) { L.pose.keys = A.keys; L.pose.loop = A.loop; L.once = A.once; L.t0 = t0; break; }
                L.scale *= fs; L.x += fx; L.y += fy; L.pose.fs *= fs; L.pose.fx += fx; L.pose.fy += fy;
            }
            for (MPose& p : L.chain) if (p.src == src) {
                if (f.play) p.t0 = t0;
                if (!f.anim.empty()) for (int s = 0; s < 2; s++) for (const DrawLayer& P : s ? d.front : d.back)
                    if (P.src == src && P.anims) for (const AnimDef& A : *P.anims)
                        if (A.name == f.anim) { p.keys = A.keys; p.loop = A.loop; p.once = A.once; p.t0 = t0; break; }
                p.fs *= fs; p.fx += fx; p.fy += fy;
            }
        }
    }
}
BoxMove MoveOf(const DrawStage& d, const DrawLayer& base, const Fired* fired, int nf) {
    const double now = NowMs();
    DrawLayer L = base;
    TriggerPose(d, fired, nf, now, L);
    BoxMove B;
    if (L.mesh) {
        const M34 M0 = PoseMat(base.pose, 0.0, true), W = ModelWorld(L, ModelTime(L));
        B.mesh = true; B.D = MulM(W, InvM(M0)); B.z = M0.a[11];
        const float n0 = std::sqrt(M0.a[0] * M0.a[0] + M0.a[4] * M0.a[4] + M0.a[8] * M0.a[8]);
        if (n0 > 1e-6f) B.f = std::sqrt(W.a[0] * W.a[0] + W.a[4] * W.a[4] + W.a[8] * W.a[8]) / n0;
        return B;
    }
    const float k = (kCamDist - LayerZ(L.depth)) / kCamDist;   // (as EmitLayerIn)
    float kx = L.x, ky = L.y, ks = L.scale;
    if (!L.pose.keys.empty()) {
        double tk = std::max(0.0, now - AnimStart(L)) / 1000.0;
        if (L.once) tk = std::min(tk, double(L.pose.keys.back().t) - 1e-4);
        float v[9]; SampleKeys(L.pose, tk, v); kx = v[0] + L.pose.fx; ky = v[1] + L.pose.fy; ks = v[6] * L.pose.fs;
    }
    const float upt = kUnitsPerTexel * ks * k, w = L.wTex * upt * L.sx, h = L.hTex * upt * L.sy, pitch = w + L.gapX * upt * L.sx;
    float ox = 0, oy = 0;
    if (L.scrollX != 0.f && w > 1.f) ox = float(std::fmod(L.scrollX * kUnitsPerTexel * k * now / 1000.0, double(pitch)));
    if (L.scrollY != 0.f && h > 1.f) oy = float(std::fmod(L.scrollY * kUnitsPerTexel * k * now / 1000.0, double(h)));
    if (L.bob != 0.f) oy += float(L.bob * kUnitsPerTexel * k * BobAt(L, now));
    const double deg = L.spin != 0.f ? std::fmod(double(L.spin) * now / 1000.0, 360.0) : 0.0;
    B.ca = float(std::cos(deg * 0.017453292519943295)); B.sa = float(std::sin(deg * 0.017453292519943295));
    B.x0 = base.x * k; B.y0 = base.y * k; B.x1 = kx * k + ox; B.y1 = ky * k + oy; B.my = h * 0.5f;
    B.f = base.scale > 1e-6f ? ks / base.scale : 1.f;
    return B;
}
void PublishPlatforms(const DrawStage* d) {
    float p[3 * kMaxPlatforms] = {}; int n = 0;
    struct Clock { bool on; Clock(const DrawStage* s) : on(s && s->moves) { if (on) { CellState& C = Cell(); C.movePub = C.moveNow; C.moveNow = NowMs(); t_now = C.moveNow; } } ~Clock() { if (on) t_now = 0; } } clock(d);
    bool pm[kMaxPlatforms] = {}, bm[kMaxSolids] = {}, km[kMaxSolids] = {}, hm[kMaxSolids] = {};   // (which ones move)
    int pid[kMaxPlatforms] = {}, bid[kMaxSolids] = {};
    uint8_t sp[kMaxPlatforms] = {}, sb[kMaxSolids] = {}, sk[kMaxSolids] = {};   // "stickyEdges"
    const bool moving = d && d->fbOn && d->fbPlatforms;
    // (falling onto a floor without ground: its boxes are there from the start of the fall, the heroes land on them)
    const bool toVoid = moving && Cell().fbFalling && VoidFloor(*d, int(Cell().fbFloor) + 2);
    const LONG floor = moving ? Cell().fbFloor + (toVoid ? 1 : 0) : 0;
    const bool falling = moving && Cell().fbFalling && !toVoid;
    customstage::g_pubFloor[t_key & 3] = int(d && d->fbOn ? Cell().fbFloor + (toVoid ? 1 : 0) : 0) + 1;
    // switches: the solid effects of the fired triggers, in fire order
    Fired fired[kMaxTrig];
    const int nf = d && !d->trig.empty() ? FiredNow(*d, fired) : 0;
    const double now = nf ? NowMs() : 0.0;
    auto solidAt = [&](const DrawLayer& L, double when) {
        bool on = !L.platformOff;
        double last = -1.0;
        for (int q = 0; q < nf; q++)
            for (const FxDef& f : d->trig[size_t(fired[q].t)].fx) {
                if (f.kind != 0 || f.solid < 0) continue;
                const double at = fired[q].at + f.delay;
                if (at > when || at < last) continue;
                for (int src : f.srcs) if (src == L.src) { on = f.solid == 1; last = at; break; }
            }
        return on;
    };
    auto solidNow = [&](const DrawLayer& L) { return solidAt(L, now); };
    // (2026-12-28, the train stage: all six CPU heroes stayed on the train that left. A trigger that has fired and switches the floor
    // off after its delay: known this long before)
    auto leaving = [&](const DrawLayer& L) { return nf > 0 && !solidAt(L, now + 6000.0); };
    uint8_t gp[kMaxPlatforms] = {}, gb[kMaxSolids] = {};
    if (d && !falling) for (int s = 0; s < 2; s++) for (const DrawLayer& L : s ? d->front : d->back) {
        if (!L.platform || L.mesh || n >= kMaxPlatforms || PlatformsHidden(L.platAlways)) continue;
        if (!solidNow(L)) continue;
        const float z = LayerZ(L.depth), k = (kCamDist - z) / kCamDist, upt = kUnitsPerTexel * L.scale * k;
        sp[n] = uint8_t((L.sticky ? 1 : 0) | (L.noDrop ? 2 : 0));
        const float w = L.wTex * upt * L.sx, cx = L.x * k;
        const float dy = moving ? d->fbDrop * L.dropRate * float(floor) : 0.f;   // (BuildFx: L.y += this; world = x k)
        p[3 * n] = cx - w * 0.5f; p[3 * n + 1] = cx + w * 0.5f;
        p[3 * n + 2] = (L.y + dy) * k + std::max(0.f, L.hTex - L.platformTop) * upt * L.sy;
        pid[n] = L.src << 8 | 255; gp[n] = leaving(L);
        if (L.boxesMove) {
            const BoxMove mv = MoveOf(*d, L, fired, nf);
            float mx = cx, my = p[3 * n + 2] - dy * k; mv.Map(mx, my);
            p[3 * n] = mx - w * 0.5f * mv.f; p[3 * n + 1] = mx + w * 0.5f * mv.f; p[3 * n + 2] = my + dy * k; pm[n] = true;
        }
        n++;
    }
    // log the set when it changes (a new stage, a floor, a switch)
    static const DrawStage* logged = nullptr;
    static float last[3 * kMaxPlatforms]; static int lastN = -1;
    const auto news = [](const float* a, const float* b, int stride, int cnt, const bool* moves) { for (int i = 0; i < cnt; i++) if (!moves[i] && memcmp(a + stride * i, b + stride * i, sizeof(float) * size_t(stride)) != 0) return true; return false; };   // (a moving one's place isn't news)
    if (d && (d != logged || n != lastN || news(p, last, 3, n, pm))) {
        logged = d; lastN = n; memcpy(last, p, sizeof(float) * 3 * size_t(n));
        Logf("customstage: %d platform(s)%s%s", n, moving ? " on floor " : "", moving ? std::to_string(floor + 1).c_str() : "");
        for (int i = 0; i < n; i++) Logf("customstage: platform %d: x %.0f..%.0f, surface y %.0f%s", i + 1, p[3 * i], p[3 * i + 1], p[3 * i + 2], pm[i] ? ", moves with its layer" : "");
    }
    // Solid boxes ("colliders", 2026-12-26), on any layer, picture or model; where the layer stands in the stage (its own
    // motion only moves them with "boxesMove"). Hero Clash only, not in Arcade; a platform layer's go with the PLATFORMS setting.
    float b[5 * kMaxSolids] = {}, kb[5 * kMaxSolids] = {}, hb[8 * kMaxSolids] = {}; int nb = 0, nk = 0, nh = 0;   // (kb: the kill boxes among them)
    if (d && selgame::HeroClash() && !selgame::ArcadeLaunch() && !falling) for (int s = 0; s < 2; s++) for (const DrawLayer& L : s ? d->front : d->back) {
        if (L.solids.empty() || (L.platform && PlatformsHidden(L.platAlways)) || !solidNow(L)) continue;
        float ox, oy, sx, sy;
        BoxMove mv; bool mvSet = false;
        const float drop = moving && (!L.mesh || d->fbModels) ? d->fbDrop * L.dropRate * float(floor) * (L.mesh ? 1.f : (kCamDist - LayerZ(L.depth)) / kCamDist) : 0.f;   // (in oy)
        if (L.mesh) {
            const M34 M = PoseMat(L.pose, 0.0, true);
            const float* A = M.a;
            ox = A[3]; oy = A[7] + (moving && d->fbModels ? d->fbDrop * L.dropRate * float(floor) : 0.f);
            sx = std::sqrt(A[0] * A[0] + A[4] * A[4] + A[8] * A[8]) * L.msx; sy = std::sqrt(A[1] * A[1] + A[5] * A[5] + A[9] * A[9]) * L.msy;
        } else {
            const float k = (kCamDist - LayerZ(L.depth)) / kCamDist, upt = kUnitsPerTexel * L.scale * k;
            ox = L.x * k; oy = (L.y + (moving ? d->fbDrop * L.dropRate * float(floor) : 0.f)) * k; sx = upt * L.sx; sy = upt * L.sy;
        }
        for (const LayerDef::Box& B : L.solids) {
            if (moving && oy + (B.y + B.h) * sy < -1000.f) continue;   // (a lower floor's)
            int& cnt = B.kind == 1 ? nk : B.kind == 2 ? nh : nb;
            if (cnt >= kMaxSolids) continue;
            if (B.kind < 2) (B.kind ? sk : sb)[cnt] = L.sticky;
            float* q = B.kind == 1 ? kb + 5 * cnt : B.kind == 2 ? hb + 8 * cnt : b + 5 * cnt;
            cnt++;
            if (B.kind == 2) { q[5] = B.dmg; q[6] = B.push; q[7] = B.lift; }
            q[0] = ox + B.x * sx; q[1] = q[0] + B.w * sx; q[2] = oy + B.y * sy; q[3] = q[2] + B.h * sy; q[4] = B.rise * sy / (B.w * sx);
            if (B.kind == 0) { bid[cnt - 1] = L.src << 8 | int(&B - L.solids.data()); gb[cnt - 1] = leaving(L); }
            if (L.boxesMove) {
                if (!mvSet) { mv = MoveOf(*d, L, fired, nf); mvSet = true; }
                float cx = (q[0] + q[1]) * 0.5f, cy = (q[2] + q[3]) * 0.5f - drop; const float hw = (q[1] - q[0]) * 0.5f * mv.f, hh = (q[3] - q[2]) * 0.5f * mv.f;
                mv.Map(cx, cy); cy += drop;
                q[0] = cx - hw; q[1] = cx + hw; q[2] = cy - hh; q[3] = cy + hh; (B.kind == 1 ? km : B.kind == 2 ? hm : bm)[cnt - 1] = true;
            }
        }
    }
    static float lastB[5 * kMaxSolids]; static int lastNb = 0;
    if (nb != lastNb || news(b, lastB, 5, nb, bm)) {
        lastNb = nb; memcpy(lastB, b, sizeof(float) * 5 * size_t(nb));
        Logf("customstage: %d solid box(es)", nb);
        for (int i = 0; i < nb; i++) Logf("customstage: solid %d: x %.0f..%.0f, y %.0f..%.0f%s", i + 1, b[5 * i], b[5 * i + 1], b[5 * i + 2], b[5 * i + 3], b[5 * i + 4] != 0.f ? (", slope " + std::to_string(b[5 * i + 4])).c_str() : "");
    }
    {   // how far each floor went since the last frame: who stands on it goes along
        constexpr int kAll = kMaxPlatforms + kMaxSolids;
        struct Fl { int id; float x, y; };
        static Fl was[kAll]; static int nWas = 0; static double wasAt = 0; static const DrawStage* wasD = nullptr;
        Fl is[kAll]; int ni = 0;
        for (int i = 0; i < n; i++) is[ni++] = {pid[i], (p[3 * i] + p[3 * i + 1]) * 0.5f, p[3 * i + 2]};
        for (int i = 0; i < nb; i++) is[ni++] = {bid[i], (b[5 * i] + b[5 * i + 1]) * 0.5f, b[5 * i + 3]};
        float od[2 * kAll] = {}, nd[2 * kAll] = {};
        const double at = NowMs();
        if (d && d->moves && d == wasD) for (int i = 0; i < nWas; i++) for (int q = 0; q < ni; q++) {
            if (was[i].id != is[q].id) continue;
            const bool mv = q < n ? pm[q] : bm[q - n];
            const float dx = is[q].x - was[i].x, dy = is[q].y - was[i].y;
            if (mv && (at - wasAt > 100.0 || (std::fabs(dx) < 120.f && std::fabs(dy) < 120.f))) { od[2 * i] = nd[2 * q] = dx; od[2 * i + 1] = nd[2 * q + 1] = dy; }   // (further in one frame: its loop began again; after a pause: any way)
            break;
        }
        PartyMoveFloors(od, nWas, nd, ni);
        memcpy(was, is, sizeof(Fl) * size_t(ni)); nWas = ni; wasAt = at; wasD = d;
    }
    PartySetPlatforms(p, n);
    PartySetSolids(b, nb);
    uint8_t go[kMaxPlatforms + kMaxSolids] = {}; memcpy(go, gp, size_t(n)); memcpy(go + n, gb, size_t(nb));
    PartySetLeaving(go, n + nb);
    const bool noFloor = d && VoidFloor(*d, customstage::g_pubFloor[t_key & 3]);
    static float lastK[5 * kMaxSolids]; static int lastNk = 0; static bool lastNo = false;
    if (nk != lastNk || noFloor != lastNo || news(kb, lastK, 5, nk, km)) {
        lastNk = nk; lastNo = noFloor; memcpy(lastK, kb, sizeof(float) * 5 * size_t(nk));
        Logf("customstage: %d kill box(es)%s", nk, noFloor ? ", no floor" : "");
        for (int i = 0; i < nk; i++) Logf("customstage: kill box %d: x %.0f..%.0f, y %.0f..%.0f", i + 1, kb[5 * i], kb[5 * i + 1], kb[5 * i + 2], kb[5 * i + 3]);
    }
    PartySetKills(kb, nk, noFloor);
    static float lastH[8 * kMaxSolids]; static int lastNh = 0;
    bool newH = nh != lastNh;   // (a moving one's place isn't news)
    for (int i = 0; i < nh && !newH; i++) newH = memcmp(hb + 8 * i + (hm[i] ? 5 : 0), lastH + 8 * i + (hm[i] ? 5 : 0), sizeof(float) * (hm[i] ? 3 : 8)) != 0;
    if (newH) {
        lastNh = nh; memcpy(lastH, hb, sizeof(float) * 8 * size_t(nh));
        Logf("customstage: %d hurt box(es)", nh);
        for (int i = 0; i < nh; i++) Logf("customstage: hurt box %d: x %.0f..%.0f, y %.0f..%.0f, damage %.0f %%, knockback %.0f, height %.0f%s", i + 1, hb[8 * i], hb[8 * i + 1], hb[8 * i + 2], hb[8 * i + 3], hb[8 * i + 5], hb[8 * i + 6], hb[8 * i + 7], hm[i] ? ", moves with its layer" : "");
    }
    PartySetHurts(hb, nh);
    PartySetSticky(sp, n, sb, nb, sk, nk);
    int ns = 0;
    for (int i = 0; i < n; i++) ns += sp[i] & 1;
    for (int i = 0; i < nb; i++) ns += sb[i];
    for (int i = 0; i < nk; i++) ns += sk[i];
    static int lastNs = 0;
    if (ns != lastNs) { lastNs = ns; Logf("customstage: sticky edges on %d platform(s) / box(es)", ns); }
    static std::string lastRoom;   // the stage the Danger Room showed
    const std::string room = d && DangerRoomActive() ? d->id : std::string();
    PartyHoloApply(!room.empty() && !lastRoom.empty() && room != lastRoom, d != nullptr);
    if (d || !DangerRoomActive()) lastRoom = room;   // (nothing drawn while the next one loads)
}
void RunTriggers(const DrawStage* d, bool active) {
    TrigRun& R = Run();
    if (d != R.d || R.serial != g_stageSerial) { R = TrigRun(); R.d = d; R.serial = g_stageSerial; FloorReset(); }   // (Publish cleared the fire times)
    PublishPlatforms(d);
    if (!d) { Cell().fightMs = -1; return; }   // (stages without triggers too: "once" layers start with the fight)
    if (InterlockedExchange(&Cell().trigReset, 0)) { ResetRound(true); R.minTimer = 999; }
    const double now = NowMs();
    if (active) {
        Signals s;
        if (ReadSignals(&s)) {
            if (s.timer > R.minTimer + 1) {   // a new round's timer
                ResetRound(true);
                Logf("customstage: triggers re-armed (timer %d, was %d)", s.timer, R.minTimer);
                R.minTimer = s.timer;
            }
            R.minTimer = std::min(R.minTimer, s.timer);
            const bool moving = R.lastFrac >= 0 && s.frac != R.lastFrac;
            R.lastFrac = s.frac;
            if (R.armed && moving) {
                R.armed = false; R.roundMs = now; R.startTimer = std::max(1, s.timer); R.minTimer = s.timer;
                for (int i = 0; i < 6; i++) R.hp[i] = R.hp0[i] = s.hp[i];
                R.lastHyper = s.hyp;
                Logf("customstage: round started (timer %d): triggers running", s.timer);
                music::RoundStarted();
            }
            if (R.roundMs >= 0) {
                int newKo = 0, newHyper = 0;
                TrackLying(now);
                for (int i = 0; i < 6; i++) { if (R.hp[i] > 0 && s.hp[i] == 0) newKo++; R.hp[i] = s.hp[i]; }
                for (int k = 0; k < 6; k++) R.hp0[k] = std::max(R.hp0[k], s.hp[k]);   // (hp0: the most it had - the bars fill up as the round starts)
                if (selgame::HeroClash()) {
                    // Hero Clash is a free-for-all (TheSplitScreenGuy 2026-12-09): the match ends when one hero is left, not when one
                    // of the game's two teams is down -> "fight" = the damage taken by every hero but the healthiest
                    // (the one closest to winning), of their health: 100 = all but one KO'd.
                    // With lives (item 21) every life counts: a hero's total = lives left after this one x its full
                    // health + health now, of (Lives - 1) x full + full; 100 = only one hero has anything left.
                    const int lives = selgame::ClashLives();
                    int tot[6], tot0[6];
                    for (int k = 0; k < 6; k++) {
                        tot[k] = s.hp[k] + selgame::ClashLivesLeft(k) * R.hp0[k];
                        tot0[k] = R.hp0[k] * lives;
                    }
                    int best = -1;
                    for (int k = 0; k < 6; k++) if (tot0[k] > 0 && (best < 0 || tot[k] * tot0[best] > tot[best] * tot0[k])) best = k;
                    int h0 = 0, h = 0;
                    for (int k = 0; k < 6; k++) if (k != best && tot0[k] > 0) { h0 += tot0[k]; h += tot[k]; }
                    if (h0 > 0) R.fight = std::max(R.fight, float(h0 - h) / float(h0));
                } else
                for (int side = 0; side < 2; side++) {   // "fight": the team that has lost the most
                    int h0 = 0, h = 0;
                    for (int k = side; k < 6; k += 2) { h0 += R.hp0[k]; h += s.hp[k]; }
                    if (h0 > 0) R.fight = std::max(R.fight, float(h0 - h) / float(h0));
                }
                // "end": who won, once per round (winner / loser masks over the 6 records)
                if (!R.ended) {
                    int win = 0, lose = 0;
                    if (selgame::HeroClash()) {
                        int left = 0, last = -1;
                        for (int k = 0; k < 6; k++) if (R.hp0[k] > 0 && (s.hp[k] > 0 || selgame::ClashLivesLeft(k) > 0)) { left++; last = k; }
                        if (left == 1) { win = 1 << last; for (int k = 0; k < 6; k++) if (R.hp0[k] > 0 && k != last) lose |= 1 << k; }
                    } else {
                        int hs[2] = {}, h0[2] = {};
                        for (int k = 0; k < 6; k++) { hs[k & 1] += s.hp[k]; h0[k & 1] += R.hp0[k]; }
                        int loser = -1;
                        if (h0[0] > 0 && h0[1] > 0) {
                            if (hs[0] == 0 && hs[1] > 0) loser = 0;
                            else if (hs[1] == 0 && hs[0] > 0) loser = 1;
                            else if (s.timer == 0 && !moving && hs[0] * h0[1] != hs[1] * h0[0]) loser = hs[0] * h0[1] < hs[1] * h0[0] ? 0 : 1;   // (time over: less of its health left)
                        }
                        if (loser >= 0) for (int k = 0; k < 6; k++) if (R.hp0[k] > 0) { if ((k & 1) == loser) lose |= 1 << k; else win |= 1 << k; }
                    }
                    if (win) {
                        R.ended = true;
                        Logf("customstage: round decided (winners %02x, losers %02x; characters %02x %02x %02x %02x %02x %02x)", win, lose, s.ch[0], s.ch[1], s.ch[2], s.ch[3], s.ch[4], s.ch[5]);
                        for (size_t i = 0; i < d->trig.size(); i++) {
                            const TrigDef& t = d->trig[i];
                            if (t.when != 10 || t.off || Cell().fire[i] >= 0 || (t.needIdx >= 0 && Cell().fire[t.needIdx] < 0)) continue;
                            const int mask = t.result == 1 ? win : t.result == 2 ? lose : (win | lose);
                            bool ok = t.who < 0 && mask;
                            for (int k = 0; k < 6 && !ok; k++) if ((mask >> k & 1) && s.ch[k] == t.who) ok = true;
                            if (ok) FireTrig(*d, int(i), now, "round end");
                        }
                    }
                }
                if (s.hyp && !R.lastHyper) newHyper = 1;
                R.lastHyper = s.hyp;
                for (int k = 0; k < newKo; k++) {
                    R.kos++;
                    for (size_t i = 0; i < d->trig.size(); i++) {
                        const TrigDef& t = d->trig[i];
                        if (t.when != 3 || t.off || (t.needIdx >= 0 && Cell().fire[t.needIdx] < 0)) continue;
                        if (t.every ? R.kos >= int(std::max(1.f, t.value)) : (R.kos == int(std::max(1.f, t.value)) && Cell().fire[i] < 0)) FireTrig(*d, int(i), now, "KO");
                    }
                }
                if (newHyper) {
                    R.hypers++;
                    for (size_t i = 0; i < d->trig.size(); i++) {
                        const TrigDef& t = d->trig[i];
                        if (t.when != 4 || t.nearR > 0.f || t.off || (t.needIdx >= 0 && Cell().fire[t.needIdx] < 0)) continue;
                        if (t.every ? R.hypers >= int(std::max(1.f, t.value)) : (R.hypers == int(std::max(1.f, t.value)) && Cell().fire[i] < 0)) FireTrig(*d, int(i), now, "hyper");
                    }
                }
                // "hyper" + "near" (COTA Samurai Shrine: the box / lanterns / tray carrier break when a hyper goes off by
                // them): while a hyper runs, once per hyper, when any fighter is within r of x
                if (s.hyp)
                    for (size_t i = 0; i < d->trig.size(); i++) {
                        const TrigDef& t = d->trig[i];
                        if (t.when != 4 || t.nearR <= 0.f || t.off || (t.needIdx >= 0 && Cell().fire[t.needIdx] < 0)) continue;
                        if (R.nearHyp[i] == R.hypers || (Cell().fire[i] >= 0 && !t.every)) continue;
                        if (FighterNear(NearX(*d, t), t.nearR)) { R.nearHyp[i] = R.hypers; FireTrig(*d, int(i), now, "hyper near"); }
                    }
                for (size_t i = 0; i < d->trig.size(); i++) {
                    const TrigDef& t = d->trig[i];
                    if (t.off || (t.needIdx >= 0 && Cell().fire[t.needIdx] < 0)) continue;
                    if (t.when == 1 && t.phase > 0.0) {
                        const double P = t.phase * 1000.0, v = t.value * 1000.0;   // (before its first moment in the loop: not yet)
                        if (Cell().fire[i] < 0 && now >= v) FireTrig(*d, int(i), v + std::floor((now - v) / P) * P, "loop phase");
                    }
                    else if (t.when == 1 && Cell().fire[i] < 0 && now >= R.roundMs + t.value * 1000.0) FireTrig(*d, int(i), R.roundMs + t.value * 1000.0, "round time");
                    else if (t.when == 2 && Cell().fire[i] < 0 && moving && s.timer * 100 <= int(t.value * R.startTimer)) FireTrig(*d, int(i), now, "timer");   // (moving: not the timer dropping to 0 after the match)
                    else if (t.when == 7 && Cell().fire[i] < 0 && R.fight * 100.f >= t.value) FireTrig(*d, int(i), now, "fight");
                    else if (t.when == 8 && s.land && (t.nearR <= 0.f || std::fabs(LandingX() - NearX(*d, t)) <= t.nearR) && (Cell().fire[i] < 0 || (t.every && now - Cell().fire[i] >= double(t.value) * 1000.0))) FireTrig(*d, int(i), now, "knockdown");
                    else if (t.when == 9 && R.camValid) {
                        const bool crossed = t.dir > 0 ? (R.lastCam < t.value && PartyStageCamX() >= t.value) : (R.lastCam > t.value && PartyStageCamX() <= t.value);
                        const bool again = t.ofIdx >= 0 ? Cell().fire[t.ofIdx] >= Cell().fire[i] : t.every;
                        if (crossed && (Cell().fire[i] < 0 || again)) FireTrig(*d, int(i), now, "camera");
                    }
                    else if (t.when == 6 && t.value > 0.f && moving) {
                        if (R.nextRand[i] <= 0) R.nextRand[i] = now + t.value * 1000.0 * (0.5 + double(rand() % 1000) / 1000.0);
                        else if (now >= R.nextRand[i]) {
                            if (t.every || Cell().fire[i] < 0) FireTrig(*d, int(i), now, "random");
                            R.nextRand[i] = now + t.value * 1000.0 * (0.5 + double(rand() % 1000) / 1000.0);
                        }
                    }
                }
                if (d->fbOn) RunFloorBreak(*d, s.land != 0, now);
            }
        }
    }
    if (R.roundMs >= 0) { R.lastCam = PartyStageCamX(); R.camValid = true; } else R.camValid = false;
    Cell().fightMs = R.roundMs;   // ("once" layers: AnimStart)
    // "after" chains (manual fires from the editor too, any time)
    for (size_t i = 0; i < d->trig.size(); i++) {
        const TrigDef& t = d->trig[i];
        if (t.when != 5 || t.ofIdx < 0 || (t.needIdx >= 0 && Cell().fire[t.needIdx] < 0)) continue;
        const double of = Cell().fire[t.ofIdx];
        if (of < 0) continue;
        const double at = of + t.value * 1000.0;
        if (now >= at && (Cell().fire[i] < 0 || (t.every && Cell().fire[i] < at))) FireTrig(*d, int(i), at, "after");
    }
}
// Game thread, every stepped frame: the stage's gravity now (the "gravity" effects in fire order, each moves it towards its own).
void RunGravity(const DrawStage* d, bool active) {
    if (Fbr().falling) return;   // (a breaking floor's fall has its own)
    float k = 1.f;
    if (d && active) {
        Fired fired[kMaxTrig];
        const int nf = FiredNow(*d, fired);
        const double now = NowMs();
        for (int q = 0; q < nf; q++)
            for (const FxDef& f : d->trig[size_t(fired[q].t)].fx)
                if (f.kind == 10 && (f.has & kFAmount)) k += (f.amount - k) * Env(f, now - fired[q].at);
    }
    PartyStageGravity(k);
}
// Game thread, every stepped frame: the stage's sounds (stagesnd) - its ambient loop, trigger loops at their envelope's
// volume, one-shots once per fire (none for a fire long past: a reloaded stage / a late frame doesn't replay it).
// Simultaneous: the matches' sounds together. A loop plays once, at the loudest match's volume; a one-shot is a little
// quieter, and the same one from two matches at (nearly) the same moment plays once.
using LoopList = std::vector<std::pair<std::wstring, float>>;
void HandLoops(const LoopList& mine) {
    static LoopList of[kKeys];
    static ULONGLONG at[kKeys] = {};
    const ULONGLONG now = GetTickCount64();
    of[t_key] = mine; at[t_key] = now;
    LoopList all;
    for (int k = 0; k < kKeys; k++) {
        if (k != t_key && (t_key == kKeys - 1 || k == kKeys - 1 || now - at[k] > 250)) continue;   // (a normal match alone; a match that isn't on any more)
        for (const auto& l : of[k]) {
            auto it = std::find_if(all.begin(), all.end(), [&](const auto& x) { return x.first == l.first; });
            if (it == all.end()) all.push_back(l); else it->second = std::max(it->second, l.second);
        }
    }
    stagesnd::SetLoops(all);
}
void PlayShot(const std::wstring& path, float vol, float pan) {
    if (t_key < kKeys - 1) {
        static std::map<std::wstring, std::pair<ULONGLONG, int>> last;   // file -> when, which match
        const ULONGLONG now = GetTickCount64();
        auto& l = last[path];
        if (l.first && l.second != t_key && now - l.first < 120) return;
        l = {now, t_key};
        vol *= 0.75f;
    }
    stagesnd::Play(path, vol, pan);
}
void RunSounds(const DrawStage* d, bool active) {
    std::vector<std::pair<std::wstring, float>> loops;
    if (!active || !d) { HandLoops(loops); return; }
    auto path = [&](const std::string& f) { return d->dir + L"\\" + Widen(f); };
    std::map<std::string, float> vol;   // loop file -> volume
    if (!d->ambFile.empty() && d->ambVol > 0.f) vol[d->ambFile] = d->ambVol;
    Fired fired[kMaxTrig];
    const int nf = FiredNow(*d, fired);
    const double now = NowMs();
    for (int q = 0; q < nf; q++) {
        const TrigDef& t = d->trig[size_t(fired[q].t)];
        const double age = now - fired[q].at;
        for (size_t k = 0; k < t.fx.size(); k++) {
            const FxDef& f = t.fx[k];
            if (f.kind != 8 || f.file.empty()) continue;
            if (f.loop) {
                const float e = Env(f, age);
                float& v = vol[f.file];   // (0 if neither the ambient nor an earlier effect has it)
                v += (f.volume - v) * e;
                continue;
            }
            const int key = fired[q].t * 32 + int(k);
            auto it = Run().played.find(key);
            if (it != Run().played.end() && it->second == fired[q].at) continue;
            if (age < f.delay) continue;
            Run().played[key] = fired[q].at;
            if (age > f.delay + 1500.0) continue;   // long past
            PlayShot(path(f.file), f.volume, f.pan);
        }
    }
    for (const auto& kv : vol) if (kv.second > 0.001f) loops.push_back({path(kv.first), kv.second});
    HandLoops(loops);
}
// The stage's lights with the light effects on them (fired triggers, oldest first). True if any effect is on.
bool LitNow(const DrawStage& d, std::vector<stagelight::Light>* out) {
    *out = d.lights;
    Fired fired[kMaxTrig];
    const int nf = FiredNow(d, fired);
    bool any = false;
    const double now = NowMs();
    for (int q = 0; q < nf; q++)
        for (const FxDef& f : d.trig[size_t(fired[q].t)].fx) {
            if (f.kind != 1 || f.light < 0 || f.light >= int(out->size())) continue;
            const float e = Env(f, now - fired[q].at);
            if (e <= 0.f) continue;
            any = true;
            stagelight::Light& l = (*out)[size_t(f.light)];
            if (f.has & kFColor) {
                l.r += (float((f.color >> 16) & 255) / 255.f - l.r) * e;
                l.g += (float((f.color >> 8) & 255) / 255.f - l.g) * e;
                l.b += (float(f.color & 255) / 255.f - l.b) * e;
            }
            if (f.has & kFIntensity) {
                if (l.off) { l.intensity = 0.f; l.off = false; }   // a light switched off in the editor: comes on from dark
                l.intensity += (f.intensity - l.intensity) * e;
            }
            if (f.has & kFRadius) l.radius += (f.radius - l.radius) * e;
        }
    return any;
}
bool SameLights(const std::vector<stagelight::Light>& a, const std::vector<stagelight::Light>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (std::fabs(a[i].r - b[i].r) > 0.002f || std::fabs(a[i].g - b[i].g) > 0.002f || std::fabs(a[i].b - b[i].b) > 0.002f ||
            std::fabs(a[i].intensity - b[i].intensity) > 0.002f || std::fabs(a[i].radius - b[i].radius) > 0.5f || a[i].off != b[i].off) return false;
    return true;
}
}  // namespace

// Danger Room (item 26) on the game thread: which stage to load in place of the match stage, and the transition.
struct CycleRun {
    std::string match;              // the playlist stage it belongs to ("" = none)
    std::string showing, last;
    std::vector<std::string> list, bag;   // bag: the stages still to come this round (shuffled; refilled when empty)
    double secs = 25, nextAt = -1, holoAt = -1, appliedAt = -1, fadeMs = 600;
    bool random = false;
    int base = -1;
    bool swapped = false;
    std::string pending;            // the next stage, picked early for the preload ("" = not yet)
    // the switch's frame times (2026-12-18): from the preload's start (or the switch) to 4 s after the new stage is on
    double watchFrom = -1, watchTo = -1, lastTick = -1, worstGap = 0; int over33 = 0, frames = 0;
    bool preOn = true; double preMs = 3, preLead = 8;   // party.ini [dangerroom] preload / preloadMs / preloadLead
} g_cyc;
void WatchReport() {
    if (g_cyc.watchFrom < 0) return;
    PROCESS_MEMORY_COUNTERS_EX pm{}; pm.cb = sizeof(pm);
    const double mb = K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pm), sizeof(pm)) ? double(pm.PrivateUsage) / 1048576.0 : 0.0;
    Logf("customstage: Danger Room switch frames (%s): worst gap %.1f ms, %d of %d over 33 ms; memory %.0f MB",
         g_cyc.preOn ? "preload on" : "preload off", g_cyc.worstGap, g_cyc.over33, g_cyc.frames, mb);
    g_cyc.watchFrom = g_cyc.watchTo = -1;
}
std::vector<std::string> g_cycChoice;   // SetCycleChoice (game thread)
bool g_cycChoiceSet = false;
int g_cycChoiceSecs = 0;
bool g_cycInOrder = false;
void SetCycleChoice(const std::vector<std::string>& ids, int secs, bool inOrder) {
    g_cycChoice = ids;
    g_cycInOrder = inOrder;
    g_cycChoiceSet = true;
    g_cycChoiceSecs = secs;
    const bool was = !g_cyc.showing.empty();
    DropPre("new Danger Room choice");
    g_cyc = CycleRun();   // (the next CycleTick starts the rotation again with it)
    InterlockedExchange(&g_holoAmt, 0);
    if (was) InterlockedIncrement(&g_gen);
}
void SetStartFloor(const std::string& id, int floor) {
    AcquireSRWLockExclusive(&g_cfgLock);
    g_startFloorId = id;
    ReleaseSRWLockExclusive(&g_cfgLock);
    InterlockedExchange(&g_startFloor, floor > 0 ? floor : 0);
    if (floor > 0) Logf("customstage: stage selector start floor %d for \"%s\"", floor + 1, id.c_str());
}
void SetDangerStartFloor(int mode) { InterlockedExchange(&g_drFloorMode, mode == 0 || mode == 1 ? mode : -1); }
void SetDangerPlatforms(int mode) { InterlockedExchange(&g_drPlatMode, mode >= 0 && mode <= 2 ? mode : -1); }
// The platforms for the stage the Danger Room shows now (its PLATFORMS row; game thread, at each switch).
void DrPickPlatforms(const std::string& id) {
    static std::mt19937 rng(static_cast<unsigned>(GetTickCount64() * 40503ull));
    const LONG mode = g_drPlatMode;
    if (mode < 0) return;
    const LONG on = mode == 0 ? 1 : mode == 1 ? 0 : LONG(rng() & 1u);
    InterlockedExchange(&g_drPlatNow, on);
    if (mode == 2) Logf("customstage: Danger Room platforms %s on %s (random per stage)", on ? "on" : "off", id.c_str());
}
// Danger Room order (TheSplitScreenGuy 2026-12-10): random, no stage twice until all were shown, no home stage in between.
std::string CycleNext() {
    static std::mt19937 rng(static_cast<unsigned>(GetTickCount64() * 2654435761ull));
    if (g_cyc.bag.empty()) {
        g_cyc.bag = g_cyc.list;
        if (g_cycChoiceSet && g_cycInOrder) std::reverse(g_cyc.bag.begin(), g_cyc.bag.end());   // (taken from the back)
        else std::shuffle(g_cyc.bag.begin(), g_cyc.bag.end(), rng);
        if (!(g_cycChoiceSet && g_cycInOrder) && g_cyc.bag.size() > 1 && g_cyc.bag.back() == g_cyc.last) std::swap(g_cyc.bag.front(), g_cyc.bag.back());   // (taken from the back)
    }
    std::string s = g_cyc.bag.back();
    g_cyc.bag.pop_back();
    g_cyc.last = s;
    return s;
}
std::string LoadId() { return g_cyc.showing.empty() ? MatchStage() : g_cyc.showing; }
std::string ShownStage() { return DangerRoomActive() && !g_cyc.showing.empty() ? g_cyc.showing : MatchStage(); }
bool DangerRoomActive() { return !g_cyc.match.empty() && !g_cyc.list.empty() && g_cyc.match == MatchStage(); }   // (music: songs change when one ends)
void CycleTick(const DrawStage* d, bool fighting) {
    const std::string match = MatchStage();
    if (g_cyc.match != match && !g_cyc.match.empty()) {   // another match / stage: back to normal
        const bool was = !g_cyc.showing.empty();
        DropPre("the match is over");
        g_cyc = CycleRun();
        InterlockedExchange(&g_holoAmt, 0);
        if (was) InterlockedIncrement(&g_gen);
    }
    const double now = NowMs();
    if (g_cyc.match.empty() && d && d->id == match && d->cycle) {   // the playlist stage just loaded: a random first stage
        g_cyc.match = match;
        g_cyc.base = d->base;
        g_cyc.secs = d->cycleSecs;
        g_cyc.random = d->cycleRandom;
        g_cyc.fadeMs = d->cycleFade * 1000.0;
        // (with the Danger Room screens' choice: from every stage - the stage file's own old list missed newer stages)
        g_cyc.list = g_cycChoiceSet ? std::vector<std::string>() : d->cycleList;
        if (g_cyc.list.empty()) { TakeList(); for (const Entry& e : g_list) if (e.id != match && !(e.id.size() > 5 && e.id.compare(e.id.size() - 5, 5, "-test") == 0)) g_cyc.list.push_back(e.id); }   // (all but test stages)
        g_cyc.list.erase(std::remove_if(g_cyc.list.begin(), g_cyc.list.end(), [&](const std::string& s) { return s == match; }), g_cyc.list.end());
        std::sort(g_cyc.list.begin(), g_cyc.list.end());
        g_cyc.list.erase(std::unique(g_cyc.list.begin(), g_cyc.list.end()), g_cyc.list.end());
        if (g_cycChoiceSet) {   // the Danger Room screen's choice (vsel, party_stages\dangerroom.ini)
            std::vector<std::string> keep;
            for (const auto& s : g_cycChoice) if (std::find(g_cyc.list.begin(), g_cyc.list.end(), s) != g_cyc.list.end()) keep.push_back(s);   // (in the choice's order)
            if (!keep.empty()) g_cyc.list.swap(keep);
            else Logf("customstage: Danger Room - no stage left after the filters, all of them");
            if (g_cycChoiceSecs == 1) g_cyc.random = true;
            else if (g_cycChoiceSecs > 1) { g_cyc.random = false; g_cyc.secs = g_cycChoiceSecs; }
        }
        g_cyc.showing = g_cyc.list.empty() ? std::string() : CycleNext();
        if (!g_cyc.showing.empty()) { DrPickPlatforms(g_cyc.showing); InterlockedIncrement(&g_gen); }
        {
            const std::wstring& ini = input::IniPath();
            g_cyc.preOn = ini.empty() || GetPrivateProfileIntW(L"dangerroom", L"preload", 1, ini.c_str()) != 0;
            g_cyc.preMs = ini.empty() ? 3 : std::max(1, std::min(16, int(GetPrivateProfileIntW(L"dangerroom", L"preloadMs", 3, ini.c_str()))));
            g_cyc.preLead = ini.empty() ? 8 : std::max(2, std::min(30, int(GetPrivateProfileIntW(L"dangerroom", L"preloadLead", 8, ini.c_str()))));
            Logf("customstage: Danger Room preload %s (%.0f ms a frame, %.0f s ahead)", g_cyc.preOn ? "on" : "off", g_cyc.preMs, g_cyc.preLead);
        }
        Logf("customstage: Danger Room \"%s\": starts on %s, %zu stages, every %s s, fade %.1f s", match.c_str(), g_cyc.showing.c_str(), g_cyc.list.size(), g_cyc.random ? "10-30 (random)" : std::to_string(int(g_cyc.secs)).c_str(), g_cyc.fadeMs / 1000.0);
        return;
    }
    if (g_cyc.match.empty() || g_cyc.list.empty()) return;
    {   // frame times around a switch (WatchReport)
        const double q = QpcMs();
        if (g_cyc.watchFrom >= 0 && g_cyc.lastTick >= 0) {
            const double gap = q - g_cyc.lastTick;
            g_cyc.worstGap = std::max(g_cyc.worstGap, gap); g_cyc.frames++;
            if (gap > 33.0) g_cyc.over33++;
        }
        g_cyc.lastTick = q;
        if (g_cyc.watchTo >= 0 && now >= g_cyc.watchTo) WatchReport();
    }
    auto watch = [&] { if (g_cyc.watchFrom < 0) { g_cyc.watchFrom = now; g_cyc.watchTo = -1; g_cyc.worstGap = 0; g_cyc.over33 = 0; g_cyc.frames = 0; } };
    if (!fighting) { g_cyc.nextAt = -1; if (g_cyc.holoAt < 0) InterlockedExchange(&g_holoAmt, 0); }
    if (fighting && g_cyc.nextAt < 0 && g_cyc.holoAt < 0) {
        const double secs = g_cyc.random ? 10.0 + double(GetTickCount64() * 2654435761ull % 20001ull) / 1000.0 : g_cyc.secs;
        g_cyc.nextAt = now + secs * 1000.0;
    }
    // the preload: the next stage picked (and kept) some seconds ahead, read and uploaded while this one plays
    if (g_cyc.preOn && g_cyc.pending.empty() && g_cyc.list.size() > 1 &&
        (g_cyc.holoAt >= 0 ? !g_cyc.swapped : g_cyc.nextAt >= 0 && now >= g_cyc.nextAt - g_cyc.preLead * 1000.0)) {
        g_cyc.pending = CycleNext();
        watch();
        if (!StartPre(g_cyc.pending, g_cyc.base)) Logf("customstage: Danger Room preload of %s not possible, loads at the switch", g_cyc.pending.c_str());
    }
    if (g_cyc.holoAt < 0 && g_cyc.nextAt >= 0 && now >= g_cyc.nextAt) { g_cyc.holoAt = now; g_cyc.swapped = false; g_cyc.appliedAt = -1; }
    if (g_cyc.holoAt < 0) return;
    const double t = now - g_cyc.holoAt;
    float amt = 1.f;
    if (!g_cyc.swapped) {
        amt = float(std::min(1.0, t / g_cyc.fadeMs));
        if (t >= g_cyc.fadeMs + 50) {
            const std::string next = g_cyc.pending.empty() ? CycleNext() : g_cyc.pending;
            g_cyc.pending.clear();
            const bool pre = g_pre && g_pre->L->id == next;
            Logf("customstage: Danger Room -> %s%s", next.c_str(), pre ? (g_pre->uploaded ? " (preloaded)" : " (preload not finished yet)") : "");
            watch();
            g_cyc.showing = next;
            g_cyc.swapped = true;
            DrPickPlatforms(next);
            const LONG gen = InterlockedIncrement(&g_gen);
            if (pre) g_pre->gen = gen;   // (TakeSnapshot takes it for this load)
            music::StageChanged();       // (Danger Room music "when the stage changes")
        }
    } else {
        if (g_cyc.appliedAt < 0 && ((d && d->id == g_cyc.showing) || t > 5000)) {
            g_cyc.appliedAt = now + 150;   // (a few frames for its textures)
            if (g_cyc.watchFrom >= 0) g_cyc.watchTo = now + 4000;
        }
        if (g_cyc.appliedAt >= 0 && now >= g_cyc.appliedAt) {
            amt = float(std::max(0.0, 1.0 - (now - g_cyc.appliedAt) / (g_cyc.fadeMs * 1.33)));
            if (amt <= 0.f) { g_cyc.holoAt = -1; g_cyc.nextAt = -1; }
        }
    }
    InterlockedExchange(&g_holoAmt, LONG(amt * 1000.f));
    InterlockedExchange(&g_holoMs, LONG(t));
}

void TakeSnapshot(int slot, bool valid) {
    if (slot < 0 || slot >= kSlots) return;
    // Which match this is: a hidden Simultaneous match has its own slot (0..2), but the one stepped last (usually match 1)
    // is drawn as the game's own picture, slot 3, like a normal match.
    const bool split = simul::Active();
    const int live = simul::LiveMatch();
    t_key = slot < kSlots - 1 ? slot : split && live >= 0 && live < kKeys - 1 ? live : kKeys - 1;
    // Loading: a finished load is applied here (textures are game-thread work); a new one starts when the
    // active stage or its files changed.
    if (Loaded* L = static_cast<Loaded*>(InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&g_done), nullptr))) {
        if (L->ok && !g_cyc.showing.empty() && L->id == g_cyc.showing && g_cyc.base >= 0) L->def.base = g_cyc.base;   // Danger Room: on the room's base
        if (L->gen == g_gen) Apply(L); else g_loadedGen = 0;   // stale: load again
        delete L;
    }
    const LONG gen = g_gen;
    if (slot == 3) UploadPre(g_pre && g_pre->gen >= 0 && g_pre->gen == gen ? g_cyc.preMs * 2 : g_cyc.preMs);   // (Danger Room preload; double while the switch waits for it)
    if (g_pre && g_pre->gen >= 0 && g_pre->gen != gen) DropPre("stale");
    if (g_pre && g_pre->gen == gen && g_loadedGen != gen) {   // the Danger Room switch to the preloaded stage
        if (g_pre->ready && g_pre->uploaded && !g_loading) {
            g_loadedGen = gen;
            PreLoad* P = g_pre;
            g_pre = nullptr;
            UsePre(P, g_cyc.base);
        }
    } else if (gen != g_loadedGen && !g_loading) {
        g_loadedGen = gen;
        std::string id = LoadId();
        if (id.empty()) {
            AcquireSRWLockExclusive(&g_drawLock);
            g_draw.reset();
            ReleaseSRWLockExclusive(&g_drawLock);
            PlayVideos(nullptr);
        } else {
            auto* L = new Loaded();
            L->gen = gen; L->id = id;
            InterlockedExchange(&g_loading, 1);
            HANDLE t = CreateThread(nullptr, 0, LoaderThread, L, 0, nullptr);
            if (t) CloseHandle(t); else { InterlockedExchange(&g_loading, 0); delete L; }
        }
    }
    KeepTextures();
    if (slot == 3) videolayer::Tick();
    Snap s;
    s.key = t_key;
    auto d = CurrentDraw();
    int stage = -1, hyp = 0;
    // The hyper flag alone doesn't hide the stage: its background box comes up a few frames later and goes a few
    // frames earlier, and in between the base stage showed (TheSplitScreenGuy 2026-12-05). The draw thread now steps aside only
    // on frames that draw the hyper box (HyperBox).
    if (valid && d && ReadStage(&stage, &hyp)) { s.active = stage == d->base; s.hyp = hyp != 0; }
    {
        static ULONGLONG last = 0;
        const ULONGLONG now = GetTickCount64();
        if (s.active && now - last >= 10000) {
            last = now;
            const LONG ok = InterlockedExchange(&g_cntOk, 0), box = InterlockedExchange(&g_cntBox, 0), ns = InterlockedExchange(&g_cntNoStage, 0),
                       nc = InterlockedExchange(&g_cntNoCam, 0), hn = InterlockedExchange(&g_cntHypNoBox, 0),
                       lt = InterlockedExchange(&g_cntLate, 0), ex = InterlockedExchange(&g_cntExc, 0);
            const LONG ff = InterlockedExchange(&g_cntFrontFallback, 0), nf = InterlockedExchange(&g_cntNoFront, 0);
            const LONG sd = InterlockedExchange(&g_cntSpliceDrop, 0);
            {
                const LONG dr = InterlockedExchange(&g_cntDraws, 0), mg = InterlockedExchange(&g_cntMerged, 0);
                if (ok) Logf("customstage: stage draws a frame %.0f, joined to the one before %.0f -> %.0f draws%s", double(dr) / ok, double(mg) / ok,
                             double(dr - mg) / ok, g_noMerge ? " (merging off: noMerge=1)" : "");
                const std::wstring ini = input::IniPath();
                g_noMerge = ini.empty() ? plat::DefNoMerge() != 0 : GetPrivateProfileIntW(L"debug", L"noMerge", plat::DefNoMerge(), ini.c_str()) != 0;
            }
            if (ff || nf || sd) Logf("customstage: front layers at the sprite block's end (no fighter tile) %ld, no sprite block at all %ld; replayed base-stage 3D draws dropped %ld", ff, nf, sd);
            if (box || ns || nc || hn || lt || ex) Logf("customstage: frames drawn %ld, hyper box %ld (of them hyper flag without the box %ld), no base stage %ld, no camera %ld, stage in a later 3D block %ld, errors %ld", ok, box, hn, ns, nc, lt, ex);
            if (g_diagReady) { Logf("customstage: a no-base-stage frame: %s", g_diag); InterlockedExchange(&g_diagReady, 0); }
            {
                std::string t;
                AcquireSRWLockExclusive(&g_leakLock);
                for (int i = 0; i < g_leakN; i++) {
                    char b[64];
                    snprintf(b, sizeof(b), " p%u/%04X/%03X/%uv x%ld", g_leak[i].phase, g_leak[i].kind, g_leak[i].tex, g_leak[i].verts, g_leak[i].n);
                    t += b;
                }
                if (g_leakOver) t += " +" + std::to_string(g_leakOver) + " more";
                g_leakN = 0; g_leakOver = 0;
                ReleaseSRWLockExclusive(&g_leakLock);
                if (!t.empty()) Logf("customstage: kept base-stage-texture draws (phase/kind/tex/verts x draws):%s", t.c_str());
            }
            if (const LONG nn = InterlockedExchange(&g_cntNorm, 0)) Logf("customstage: normal-map passes drawn %ld (%zu lights)", nn, g_nl.size());
        }
    }
    static bool was[kSlots] = {};
    if (slot == 3 && !split) for (int i = 0; i < 3; i++) was[i] = false;   // (no Simultaneous matches any more)
    if (s.active != was[slot]) { was[slot] = s.active; Logf("customstage: slot %d custom stage %s", slot, s.active ? "on" : "off"); }
    {
        // the stage's lights / effect kit / fighter-light settings replace its base stage's while any slot shows it
        bool any = false;
        for (bool w : was) any |= w;
        const DrawStage* want = any && d ? d.get() : nullptr;
        if (want != g_applied) {
            g_applied = want;
            static std::shared_ptr<const DrawStage> keep;   // keeps the applied one alive (pointer compare above)
            keep = want ? d : nullptr;
            g_lit = want ? want->lights : std::vector<stagelight::Light>();
            g_litOn = false;
            if (want) {
                stagelight::SetOverride(want->base, want->lights);
                stagecfg::SetCustom(want->base, want->cfg);
                InterlockedExchange(&g_ovKit, want->kit);
                InterlockedExchange(&g_ovBase, want->base);
                Logf("customstage: lighting on (base %02X): %zu lights, effects kit %d", want->base, want->lights.size(), want->kit);
            } else {
                InterlockedExchange(&g_ovBase, -1);
                stagelight::SetOverride(-1, {});
                stagecfg::SetCustom(-1, nullptr);
                Logf("customstage: lighting off");
            }
        }
    }
    if (g_flashOn < 0) g_flashOn = GetFileAttributesW((g_gameDir + L"\\party_flashshot.txt").c_str()) != INVALID_FILE_ATTRIBUTES ? 1 : 0;
    if (g_flashOn > 0) {
        static int shots = 0;
        static ULONGLONG lastShot = 0;
        if (InterlockedExchange(&g_flashWant, 0) && s.active && !Run().armed && Run().roundMs >= 0 && shots < 16 && GetTickCount64() - lastShot > 250) {
            lastShot = GetTickCount64();
            const std::wstring p = g_gameDir + L"\\flashshot_" + std::to_wstring(shots++) + L".png";
            Logf("customstage: flash shot %d (%s)", shots - 1, g_diag);
            CloseHandle(CreateThread(nullptr, 0, [](LPVOID a) -> DWORD {
                std::wstring* w = static_cast<std::wstring*>(a); std::string e;
                menuovl::Shot(*w, 0.5, &e); delete w; return 0; }, new std::wstring(p), 0, nullptr));
        }
    }
    if (slot == 3) {   // once a frame (in Simultaneous too: the match stepped last; slot 0 is match 1's result card then)
        CycleTick(d.get(), s.active && Run().roundMs >= 0);
        InterlockedExchange(&g_drPlatLive, g_drPlatMode >= 0 && DangerRoomActive() ? 1 : 0);
    }
    // The stage's ends (Stage width, else Max width) also limit a regular match's camera (2026-12-21); a normal match only,
    // not the Simultaneous cells.
    {
        const bool on = s.active && d && g_applied == d.get() && g_liveSet;
        if (slot == 3) PartyRegularWalls(on ? g_liveMaxW : 0.f, on ? g_liveStageW : 0.f, on ? g_liveStageC : 0.f);
    }
    // The round's triggers and their sounds: each Simultaneous match its own (Cell / Run / Fbr; 2026-12-23).
    RunTriggers(d.get(), s.active);
    RunGravity(d.get(), s.active);
    RunSounds(d.get(), s.active && g_applied == d.get() && d);
    // Light effects: the override follows them while any runs (and once more after). The lights belong to the stage, which all
    // matches share: they follow the first match still fighting.
    if (d && g_applied == d.get() && (!split || t_key == simul::FirstRunningCell())) {
        std::vector<stagelight::Light> lit;
        const bool on = LitNow(*d, &lit);
        if ((on || g_litOn) && !SameLights(lit, g_lit)) { stagelight::SetOverride(d->base, lit); g_lit = lit; }
        g_litOn = on;
    }
    AcquireSRWLockExclusive(&g_snapLock);
    g_snap[slot] = s;
    ReleaseSRWLockExclusive(&g_snapLock);
}

int FxStage(int stage) {
    if (stage < 0 || stage != g_ovBase) return -2;
    return int(g_ovKit);
}

namespace {
// The fighters' shadows' light per slot this frame (draw thread: set by Rewrite, read by shadow.cpp right after).
struct ShLight { bool on = false; float L[3] = {}; float dark = 1.f; int nWall = 0; ShadowWall wall[8]; std::shared_ptr<const WallMask> keep[8]; } g_shNow[kSlots];   // wall: WallsNow (keep: its mask stays alive)
void PublishShadow(int slot, bool drawn, const DrawStage* d) {
    ShLight& S = g_shNow[slot];
    const FxFrame& F = g_fxf;
    S.on = drawn && F.sh;
    S.nWall = 0;
    if (!S.on) return;
    // "wall" layers with a painted floor seam ("shadowFoot"): their depth, the seam's height and their x span (shadow.cpp
    // stands the wall where the camera ray through the seam meets the floor, so the shadow bends on the painted seam)
    if (d) for (const DrawLayer& B : d->back) {
        const DrawLayer& L = Eff(B);
        if (!B.wallMask || !L.alpha || L.depth >= 0.f || S.nWall >= 8) continue;
        const bool row = B.shadowFoot > 0.f;
        if (L.repeat && !row) continue;   // (auto: one copy only)
        const float z = LayerZ(L.depth), k = (kCamDist - z) / kCamDist, upt = kUnitsPerTexel * L.scale * k;
        const float w = L.wTex * upt * L.sx, cx = L.x * k;
        S.keep[S.nWall] = B.wallMask;
        ShadowWall& q = S.wall[S.nWall++];
        q.z = z; q.y0 = L.y * k; q.ty = upt * L.sy / (L.shadowFoot == -2.f ? L.picKy : 1.f); q.below = row; q.m = B.wallMask.get();
        if (row && L.repeat) { q.x0 = -1e9f; q.tx = 2e9f; }
        else { q.x0 = cx - w * 0.5f; q.tx = w / float(B.wallMask->w); }
    }
    float a = F.shAngle, h = F.shHeight, dk = F.shDark;
    if (F.shFlicker > 0.f) {   // a fire's light: the shadows waver, now darker now lighter
        const float t = float(NowMs() / 1000.0), k = F.shFlicker;
        const float n1 = 0.5f * (std::sin(t * 17.3f) + std::sin(t * 7.1f + 1.3f)), n2 = 0.5f * (std::sin(t * 11.7f + 2.f) + std::sin(t * 4.3f));
        dk *= 1.f - k * 0.35f * (0.5f + 0.5f * n1);
        a += k * 7.f * n2;
        h += k * 3.f * n1;
    }
    const float ar = a * 0.0174532925f, er = std::max(5.f, std::min(89.f, h)) * 0.0174532925f;
    // the direction the light travels (x right, y up, z towards the camera): from the light's side, down
    S.L[0] = std::sin(ar) * std::cos(er); S.L[1] = -std::sin(er); S.L[2] = -std::cos(ar) * std::cos(er);
    S.dark = std::max(0.f, dk);
    if (d && d->shFollowSrc >= 0 && shadow::Follow()) {   // the sun turns with the model (item 35)
        const DrawLayer* M = nullptr;
        for (const DrawLayer& q : d->back) if (q.src == d->shFollowSrc) { M = &q; break; }
        if (!M) for (const DrawLayer& q : d->front) if (q.src == d->shFollowSrc) { M = &q; break; }
        if (M) {
            auto unitCols = [](const M34& m, float R[9]) {   // the rotation (columns normalised: no scale)
                for (int c = 0; c < 3; c++) {
                    const float l = std::sqrt(m.a[c] * m.a[c] + m.a[4 + c] * m.a[4 + c] + m.a[8 + c] * m.a[8 + c]);
                    for (int r = 0; r < 3; r++) R[r * 3 + c] = l > 1e-9f ? m.a[r * 4 + c] / l : (r == c ? 1.f : 0.f);
                }
            };
            float loc[3];
            if (d->shSunSet) { for (int q = 0; q < 3; q++) loc[q] = d->shSun[q]; }
            else {   // the angle / height light, as it is at the model's rest pose
                float R0[9]; unitCols(ModelWorld(*M, 0.0), R0);
                for (int c = 0; c < 3; c++) loc[c] = R0[c] * S.L[0] + R0[3 + c] * S.L[1] + R0[6 + c] * S.L[2];
            }
            float R[9]; unitCols(ModelWorld(*M, ModelTime(*M)), R);
            float w[3];
            for (int r = 0; r < 3; r++) w[r] = R[r * 3] * loc[0] + R[r * 3 + 1] * loc[1] + R[r * 3 + 2] * loc[2];
            const float wl = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
            if (wl > 1e-6f && w[1] < -0.05f * wl) {   // (a sun under the floor: kept as it was)
                if (shadow::Follow() == 2 && w[2] > 0.f) w[2] = -w[2];
                for (int q = 0; q < 3; q++) S.L[q] = w[q] / wl;
            }
        }
    }
}
}  // namespace

Reflection g_rfNow[kSlots];
bool ReflectNow(int slot, Reflection* r) {
    if (slot < 0 || slot >= kSlots || g_rfNow[slot].amount <= 0.f) return false;
    *r = g_rfNow[slot];
    return true;
}
bool ShadowNow(int slot, float L[3], float* dark) {
    if (slot < 0 || slot >= kSlots || !g_shNow[slot].on) return false;
    L[0] = g_shNow[slot].L[0]; L[1] = g_shNow[slot].L[1]; L[2] = g_shNow[slot].L[2];
    *dark = g_shNow[slot].dark;
    return true;
}
int WallsNow(int slot, ShadowWall* w, int max) {
    if (slot < 0 || slot >= kSlots || !g_shNow[slot].on) return 0;
    const int n = std::min(max, g_shNow[slot].nWall);
    for (int i = 0; i < n; i++) w[i] = g_shNow[slot].wall[i];
    return n;
}

bool Rewrite(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes,
             int& outCount) {
    if (slot < 0 || slot >= kSlots || !buf || bytes <= 0) return false;
    g_shNow[slot].on = false;
    g_rfNow[slot] = Reflection{};
    AcquireSRWLockShared(&g_snapLock);
    Snap s = g_snap[slot];
    ReleaseSRWLockShared(&g_snapLock);
    if (!s.active) return false;
    t_key = s.key;
    ProfTick();
    const double pr0 = g_prof.on ? QpcMs() : 0;
    auto d = CurrentDraw();
    if (!d) return false;
    g_spliceN = hyperbg::SplicedCount(slot);
    const double pr1 = g_prof.on ? QpcMs() : 0;
    // Moving platforms: drawn where they were when the heroes in this picture stood on them, not where they are by now
    if (d->moves) { const double at = Cell().movePub; if (NowMs() - at < 100.0) t_now = at; }
    const bool r = RewriteInner(d.get(), buf, bytes, count, out, outBytes, outCount);   // d stays alive for the call
    const double pr2 = g_prof.on ? QpcMs() : 0;
    PublishShadow(slot, r, d.get());
    t_now = 0;
    if (g_prof.on) { g_prof.part[StageProf::kDraw] += pr1 - pr0; g_prof.part[StageProf::kInner] += pr2 - pr1; g_prof.part[StageProf::kShadow] += QpcMs() - pr2; }
    g_rfNow[slot] = r && d->rfAmt > 0.f ? Reflection{d->rfAmt, d->rfColor, d->rfFade, d->rfRipple, d->rfSquash} : Reflection{};
    if (r) {   // the fighters' tint (shaderfx: lapses once frames stop coming)
        const FxFrame& F = g_fxf;
        shaderfx::SetFighterTint(float((F.ftColor >> 16) & 255) / 255.f, float((F.ftColor >> 8) & 255) / 255.f, float(F.ftColor & 255) / 255.f,
                                 F.ftAmount, F.ftGlow);
    }
    if (r && s.hyp) InterlockedIncrement(&g_cntHypNoBox);
    return r;
}

namespace {
bool RewriteInner(const DrawStage* d, const uint8_t* buf, int bytes, int count, std::vector<uint8_t>& out,
                  int& outBytes, int& outCount) {
    __try {
        const double pp0 = g_prof.on ? QpcMs() : 0;
        // Pre-pass: where the last fighter sprite tile of the sprite block is (front layers go right after it), and
        // whether this frame shows the base stage at all (its scenery textures C10..C3F in the first 3D block): the
        // VERSUS screen before the match is 3D too and was replaced by the stage (TheSplitScreenGuy 2026-12-05).
        int lastSprite = -1, lastP3 = -1;
        bool stageSeen = false, hyperBox = false;
        int stPh[5] = {}, d3Ph[5] = {}, projs = 0;   // diagnostics: stage-texture / all 3D draws per phase
        {
            int off = 0, phase = 0;
            for (int i = 0; i < count && off + 0x18 <= bytes; i++) {
                auto* h = reinterpret_cast<const uint32_t*>(buf + off);
                if (h[0] >= 0x2000 && h[0] <= 0x2003) {
                    d3Ph[phase]++;
                    if ((h[3] & 0xFFFF) >= 0xC10 && (h[3] & 0xFFFF) <= 0xC3F) stPh[phase]++;
                }
                if (h[0] == 4 && h[1] == 0x80) projs++;
                if (phase == 0 && h[0] >= 0x2000 && h[0] <= 0x2003 && (h[3] & 0xFFFF) >= 0xC10 && (h[3] & 0xFFFF) <= 0xC3F) stageSeen = true;
                if (phase == 0 && h[0] >= 0x2000 && h[0] <= 0x2003) {
                    const uint32_t tx = h[3] & 0xFFFF;
                    g_stTex[tx >> 3] |= uint8_t(1u << (tx & 7));
                    if (tx == 0xC5A || tx == 0xC52 || tx == 0xC61) hyperBox = true;   // the hyper background's box planes
                }
                if (h[0] == 4 && h[1] == 0x80) {
                    const bool flat = FlatProj(reinterpret_cast<const float*>(buf + off + 0x18));
                    if (flat) phase = phase == 0 ? 1 : phase == 2 ? 3 : phase;
                    else if (phase == 1) phase = 2;
                    else if (phase >= 3) phase = 4;
                }
                if (phase == 3 && SpriteTile(h[0], h[3] & 0xFFFF)) lastSprite = i;
                if (phase == 3) lastP3 = i;
                off += int(h[1]) + 0x18;
            }
        }
        if (g_prof.on) g_prof.part[StageProf::kPre] += QpcMs() - pp0;
        // No fighter tile in the sprite block (hyper start frames: TheSplitScreenGuy 2026-12-07, the front layers blinked out):
        // put the front layers at the end of the sprite block instead of leaving them out.
        if (lastSprite < 0 && lastP3 >= 0) { lastSprite = lastP3; InterlockedIncrement(&g_cntFrontFallback); }
        if (lastSprite < 0 && stageSeen && !hyperBox) InterlockedIncrement(&g_cntNoFront);
        if (hyperBox) { InterlockedIncrement(&g_cntBox); return false; }   // the hyper background covers the stage (hyperbg)
        if (!stageSeen) {
            InterlockedIncrement(&g_cntNoStage);
            if (!g_diagReady) {   // (the KO flash: the game's own white frames; no shot for them any more)
                auto* h0 = reinterpret_cast<const uint32_t*>(buf);
                const uint32_t clr = count > 0 && h0[0] == 0x4000 && h0[1] >= 0x18 * 4 ? *reinterpret_cast<const uint32_t*>(buf + 0x18 + 0x14) : 0;
                snprintf(g_diag, sizeof(g_diag), "cmds %d, projections %d, stage-tex draws per phase %d/%d/%d/%d/%d, 3D draws per phase %d/%d/%d/%d/%d, clear %08X (stage frames' %08X)",
                         count, projs, stPh[0], stPh[1], stPh[2], stPh[3], stPh[4], d3Ph[0], d3Ph[1], d3Ph[2], d3Ph[3], d3Ph[4], clr, g_clrStage);
                g_diagReady = 1;
            }
            return false;
        }
        out.clear();
        out.reserve(size_t(bytes) + 96 * 1024);
        g_mergeAt = SIZE_MAX;
        const double pf0 = g_prof.on ? QpcMs() : 0;
        BuildFx(*d);   // the triggers' effects this frame (g_fxf)
        if (g_prof.on) g_prof.part[StageProf::kFx] += QpcMs() - pf0;
        g_shx = g_fxf.shx; g_shy = g_fxf.shy;
        const bool frontFlash = g_fxf.any && g_fxf.flashA[1] >= 0.004f;
        int n = 0, phase = 0;
        bool inserted = false, late = false;
        float cam[32] = {};
        bool haveCam = false;
        // the stream's latest projection / model / states (put back after the front layers)
        const uint8_t* lastProj = nullptr; const uint8_t* lastModel = nullptr;
        uint32_t st[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
        int off = 0;
        for (int i = 0; i < count && off + 0x18 <= bytes; i++) {
            auto* h = reinterpret_cast<const uint32_t*>(buf + off);
            const uint32_t kind = h[0], size = h[1], tex = h[3] & 0xFFFF;
            const int len = int(size) + 0x18;
            if (off + len > bytes) break;
            const uint8_t* data = buf + off + 0x18;
            if (i == 0 && kind == 0x4000 && h[2] == 4 && size % 4 == 0 && size / 4 >= 0x18) {
                // the frame's clear quad: the stage's background colour
                out.insert(out.end(), buf + off, buf + off + len);
                n++;
                const uint32_t stride = size / 4;
                g_clrStage = *reinterpret_cast<const uint32_t*>(data + 0x14);
                for (uint32_t v = 0; v < 4; v++)
                    *reinterpret_cast<uint32_t*>(out.data() + out.size() - size + v * stride + 0x14) = 0xFF000000u | g_fxf.bg;
            } else if (kind == 4 && size == 0x80) {
                const bool flat = FlatProj(reinterpret_cast<const float*>(data));
                if (flat) phase = phase == 0 ? 1 : phase == 2 ? 3 : phase;
                else if (phase == 1) phase = 2;
                else if (phase >= 3) phase = 4;
                out.insert(out.end(), buf + off, buf + off + len);
                n++;
                lastProj = buf + off;
                if (!flat && phase == 0 && !inserted) {
                    inserted = true;
                    memcpy(cam, data, sizeof(cam));
                    haveCam = true;
                    if (Cell().fbFalling && FallTrace()) {   // (fall jitter check: the stream's view vs the published fall height)
                        static unsigned dn = 0;
                        if (dn++ < 400) Logf("falldraw yp %.1f view %.2f %.2f %.2f | %.2f %.2f %.2f", float(Cell().fbYp), cam[28], cam[29], cam[30], cam[12], cam[13], cam[14]);
                    }
                    SetModelCam(cam);
                    Setup(out, n);
                    const double pl0 = g_prof.on ? QpcMs() : 0;
                    FrameLights(*d);
                    if (g_prof.on) g_prof.part[StageProf::kLights] += QpcMs() - pl0;
                    const uint32_t hc = g_fxf.hazeColor;
                    g_haze = {g_fxf.hazeAmt, LayerZ(d->hazeZ0), LayerZ(d->hazeZ1), float((hc >> 16) & 255) / 255.f, float((hc >> 8) & 255) / 255.f, float(hc & 255) / 255.f};
                    // Floor layers ("floor", TheSplitScreenGuy 2026-12-09): pictures of the ground. When a stage has one, the order is
                    // the layers at / behind the floor's far edge, the floor, the floor layers, the other back layers (they
                    // stand on the ground: drawn over it whatever their depth), then "over the floor". Without one, as before:
                    // every back layer, the floor, "over the floor".
                    bool anyFloor = false;
                    float edge = 0.f;   // the floor's far edge as a depth: its own, else the farthest back layer
                    for (const DrawLayer& B : d->back) { anyFloor |= B.isFloor; if (!B.isFloor) edge = std::min(edge, B.depth); }
                    if (d->floorFar < 0.f) edge = d->floorFar;
                    for (const DrawLayer& B : d->back) {
                        const DrawLayer& L = Eff(B);
                        if (!L.overFloor && !L.isFloor && (!anyFloor || L.underFloor || L.depth <= edge) && L.alpha) EmitLayer(out, n, L, cam[0]);   // (opacity 0: nothing to draw - a trigger's layer waiting)
                    }
                    EmitFloor(out, n, *d, cam[0]);
                    if (anyFloor) {
                        for (const DrawLayer& B : d->back) { const DrawLayer& L = Eff(B); if (L.isFloor && L.alpha) EmitLayer(out, n, L, cam[0]); }
                        for (const DrawLayer& B : d->back) {
                            const DrawLayer& L = Eff(B);
                            if (!L.overFloor && !L.isFloor && !L.underFloor && L.depth > edge && L.alpha) EmitLayer(out, n, L, cam[0]);
                        }
                    }
                    for (const DrawLayer& B : d->back) {   // "over the floor" (TheSplitScreenGuy 2026-12-05)
                        const DrawLayer& L = Eff(B);
                        if (L.overFloor && !L.isFloor && L.alpha) EmitLayer(out, n, L, cam[0]);
                    }
                    EmitFlash(out, n, *d, 0, cam[0]);
                    EmitHolo(out, n, *d, cam[0]);
                    EmitHoloFloor(out, n, *d);
                }
            } else if (kind == 6 && size == 0x18) {
                // fog (r, g, b, a, start, end in view distance; Training: black from ~1 500): pushed far out
                float f6[6];
                memcpy(f6, data, sizeof(f6));
                f6[4] = 1e6f; f6[5] = 2e6f;
                Cmd(out, n, 6, f6, sizeof(f6), 1, 0);
            } else if (i < g_spliceN && kind >= 0x2000 && kind <= 0x2003) {
                InterlockedIncrement(&g_cntSpliceDrop);   // the replayed base stage (hyper "no effect"): all of it goes
            } else if (StageDraw(kind, tex, phase)) {
                if (phase >= 4 && !late) { late = true; InterlockedIncrement(&g_cntLate); }   // dropped
            } else {
                out.insert(out.end(), buf + off, buf + off + len);
                n++;
                if (phase >= 1 && kind >= 0x2000 && kind <= 0x2003 && (g_stTex[tex >> 3] & (1u << (tex & 7)))) {   // (debug, see NoteLeak)
                    NoteLeak(uint32_t(phase), kind, tex, h[2]);
                    if (g_flashOn > 0 && !(kind >= 0x2002 && (tex == 0xC10 || tex == 0xC12))) InterlockedExchange(&g_flashWant, 1);
                }
                if (kind == 7 && size == 0x40) lastModel = buf + off;
                if (size == 4 && (kind == 1 || kind == 2 || kind == 8 || kind == 9))
                    st[kind == 1 ? 0 : kind == 2 ? 1 : kind == 8 ? 2 : 3] = *reinterpret_cast<const uint32_t*>(data);
            }
            if (i == lastSprite && haveCam && (!d->front.empty() || frontFlash)) {
                // front layers: the stage camera, our quads, then the stream's own projection / model / states back
                Cmd(out, n, 4, cam, sizeof(cam), 1, 0);
                Setup(out, n);
                for (const DrawLayer& B : d->front) {
                    const DrawLayer& L = Eff(B);
                    if (L.alpha) EmitLayer(out, n, L, cam[0]);
                }
                EmitFlash(out, n, *d, 1, cam[0]);
                if (lastProj) { out.insert(out.end(), lastProj, lastProj + 0x18 + 0x80); n++; }
                if (lastModel) { out.insert(out.end(), lastModel, lastModel + 0x18 + 0x40); n++; }
                const uint32_t kinds[4] = {1, 2, 8, 9};
                for (int k = 0; k < 4; k++) if (st[k] != 0xFFFFFFFFu) StateE(out, n, kinds[k], st[k]);
            }
            off += len;
        }
        if (!inserted) { InterlockedIncrement(&g_cntNoCam); return false; }   // no stage camera in this frame: leave it
        InterlockedIncrement(&g_cntOk);
        outBytes = int(out.size());
        outCount = n;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        InterlockedIncrement(&g_cntExc);
        return false;
    }
}
}  // namespace

// ---- editor API ---------------------------------------------------------------------------------------------
namespace {
std::string JsonStr(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
        else o += c;
    }
    return o + "\"";
}
void Touch(const std::string& id) { if (id == MatchStage()) InterlockedIncrement(&g_gen); }
bool WriteAt(const std::wstring& path, const std::string& data, size_t offset) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), offset ? L"r+b" : L"wb") || !f) return false;
    bool ok = _fseeki64(f, int64_t(offset), SEEK_SET) == 0 && fwrite(data.data(), 1, data.size(), f) == data.size();
    fclose(f);
    return ok;
}
}  // namespace

bool TabsApi(bool get, bool post, const std::string& path, const std::string& body, int* status, std::string* out, const char** type);
bool Api(bool get, bool post, const std::string& path, const std::string& body, int* status, std::string* out,
         const char** type) {
    *type = "text/plain";
    *status = 200;
    if (TabsApi(get, post, path, body, status, out, type)) return true;
    const std::wstring root = StagesDir();
    auto split = [](const std::string& rest) {
        std::vector<std::string> v;
        size_t a = 0;
        for (;;) { size_t b = rest.find('/', a); v.push_back(rest.substr(a, b == std::string::npos ? std::string::npos : b - a)); if (b == std::string::npos) break; a = b + 1; }
        return v;
    };
    // The MvC2 stages' "plays" setting: GET /api/cstage-plays -> {"00":0,...}; POST /api/cstage-plays/<hex id>/<0|1|2|3> (3 = hidden)
    if (path.rfind("/api/cstage-plays", 0) == 0) {
        if (get && path == "/api/cstage-plays") {
            LoadBuiltinPlays();
            std::string j = "{";
            for (int id = 0; id <= 0x10; id++) {
                char b[16];
                snprintf(b, sizeof(b), "%s\"%02X\":%d", id ? "," : "", id, BuiltinPlays(id));
                j += b;
            }
            *out = j + "}";
            *type = "application/json";
            return true;
        }
        auto parts = split(path.size() > 18 ? path.substr(18) : std::string());
        if (!post || parts.size() != 2 || parts[0].size() != 2 || parts[1].size() != 1) { *status = 400; *out = "bad request"; return true; }
        const int id = int(strtol(parts[0].c_str(), nullptr, 16)), v = parts[1][0] - '0';
        if (id < 0 || id > 0x10 || v < kPlaysBoth || v > kPlaysHidden) { *status = 400; *out = "bad value"; return true; }
        wchar_t k[4], val[4];
        swprintf_s(k, L"%02X", id);
        swprintf_s(val, L"%d", v);
        if (!WritePrivateProfileStringW(L"plays", k, v ? val : nullptr, PlaysIni().c_str())) { *status = 500; *out = "can't write plays.ini"; return true; }
        InterlockedExchange(&g_builtinPlays[id], v);
        Logf("customstage: MvC2 stage %02X plays in %s", id, v == kPlaysRegular ? "regular matches only" : v == kPlaysClash ? "Hero Clash only" : v == kPlaysHidden ? "no match (hidden)" : "both");
        *out = "ok";
        return true;
    }
    if (get && path == "/api/cstage") {
        std::string j = "{\"match\":" + JsonStr(MatchStage()) + ",\"stages\":[";
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((root + L"\\*").c_str(), &fd);
        bool first = true;
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
                std::wstring w = fd.cFileName;
                std::string id(w.begin(), w.end());
                if (!ValidId(id)) continue;
                std::string text, name = id;
                JVal jv;
                if (ReadFileAll(root + L"\\" + w + L"\\stage.json", &text) && ParseJson(text, &jv)) name = jv.str("name", id.c_str());
                j += std::string(first ? "" : ",") + "{\"id\":" + JsonStr(id) + ",\"name\":" + JsonStr(name) + "}";
                first = false;
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        *out = j + "]}";
        *type = "application/json";
        return true;
    }
    if (path.rfind("/api/cstage/", 0) == 0) {
        auto parts = split(path.substr(12));
        // the editor's trigger buttons: POST /api/cstage/<id>/fire/<n> (1-based) and /api/cstage/<id>/reset act on
        // the game when its match stage is that stage and loaded (else 409: nothing to show it on)
        if (post && parts.size() >= 2 && ValidId(parts[0]) && (parts[1] == "fire" || parts[1] == "reset")) {
            auto d = CurrentDraw();
            if (!d || d->id != parts[0]) { *status = 409; *out = "not the stage in the game"; return true; }
            if (parts[1] == "reset") { for (CellState& c : g_cells) InterlockedExchange(&c.trigReset, 1); *out = "ok"; return true; }
            const int i = parts.size() == 3 ? atoi(parts[2].c_str()) - 1 : -1;
            if (i < 0 || i >= int(d->trig.size()) || i >= kMaxTrig) { *status = 400; *out = "no such trigger"; return true; }
            if (d->fbOn && d->trig[size_t(i)].name.rfind("Floor break", 0) == 0) {   // the real break (lift + fall), at the floor it is on
                for (CellState& c : g_cells) InterlockedExchange(&c.fbForce, 1);
                Logf("customstage: floor break asked for (editor)");
                *out = "ok";
                return true;
            }
            { const double at = NowMs(); for (CellState& c : g_cells) c.fire[i] = at; }
            Logf("customstage: trigger %d \"%s\" fired (editor)", i + 1, d->trig[size_t(i)].name.c_str());
            *out = "ok";
            return true;
        }
        if (parts.empty() || !ValidId(parts[0]) || parts.size() > 2) { *status = 400; *out = "bad id"; return true; }
        const std::wstring dir = root + L"\\" + Widen(parts[0]);
        if (get && parts.size() == 1) {
            if (!ReadFileAll(dir + L"\\stage.json", out)) { *status = 404; *out = "no stage"; return true; }
            *type = "application/json";
            return true;
        }
        if (get && parts.size() == 2) {
            if (!(ValidFile(parts[1]) || ValidModel(parts[1])) || !ReadFileAll(dir + L"\\" + Widen(parts[1]), out)) { *status = 404; *out = "no file"; return true; }
            *type = ValidModel(parts[1]) ? "text/plain" : _stricmp(parts[1].c_str() + parts[1].size() - 4, ".wav") == 0 ? "audio/wav" : "image/png";
            return true;
        }
        if (post && parts.size() == 1) {
            JVal jv;
            if (!ParseJson(body, &jv) || jv.t != JVal::Obj) { *status = 400; *out = "not valid json"; return true; }
            CreateDirectoryW((g_gameDir + L"\\party_stages").c_str(), nullptr);
            CreateDirectoryW(root.c_str(), nullptr);
            CreateDirectoryW(dir.c_str(), nullptr);
            if (!WriteAt(dir + L"\\stage.json", body, 0)) { *status = 500; *out = "write failed"; return true; }
            Touch(parts[0]);
            *out = "ok";
            return true;
        }
        *status = 405; *out = "method";
        return true;
    }
    // Tests (2026-12-08, ext texture ids): POST /api/cstage-test/<id> makes <id> the match's custom stage right away
    // (the base MvC2 stage stays whatever the match is on), so stage switches can be run in one match.
    if (post && path.rfind("/api/cstage-test/", 0) == 0) {
        const std::string id = path.substr(17);
        if (!id.empty() && !ValidId(id)) { *status = 400; *out = "bad id"; return true; }
        SetMatchStage(id, false);
        *out = "ok";
        return true;
    }
    // Tests / clips (2026-12-24): POST /api/cstage-platforms/0|1 = the stage selector's PLATFORMS setting, in the running match
    if (post && (path == "/api/cstage-platforms/0" || path == "/api/cstage-platforms/1")) {
        SetPlatformsOn(path.back() == '1');
        *out = "ok";
        return true;
    }
    if (post && path.rfind("/api/cstage-up/", 0) == 0) {
        auto parts = split(path.substr(15));
        if (parts.size() != 3 || !ValidId(parts[0]) || !(ValidFile(parts[1]) || ValidModel(parts[1]))) { *status = 400; *out = "bad path"; return true; }
        const std::wstring dir = root + L"\\" + Widen(parts[0]);
        CreateDirectoryW((g_gameDir + L"\\party_stages").c_str(), nullptr);
        CreateDirectoryW(root.c_str(), nullptr);
        CreateDirectoryW(dir.c_str(), nullptr);
        size_t offset = size_t(_strtoui64(parts[2].c_str(), nullptr, 10));
        if (offset > 64u * 1024 * 1024 || !WriteAt(dir + L"\\" + Widen(parts[1]), body, offset)) { *status = 500; *out = "write failed"; return true; }
        Touch(parts[0]);
        *out = "ok";
        return true;
    }
    if (post && path.rfind("/api/cstage-delfile/", 0) == 0) {
        auto parts = split(path.substr(20));
        if (parts.size() != 2 || !ValidId(parts[0]) || !(ValidFile(parts[1]) || ValidModel(parts[1]))) { *status = 400; *out = "bad path"; return true; }
        DeleteFileW((root + L"\\" + Widen(parts[0]) + L"\\" + Widen(parts[1])).c_str());
        Touch(parts[0]);
        *out = "ok";
        return true;
    }
    // Duplicate (editor stage card menu, TheSplitScreenGuy 2026-12-09): POST /api/cstage-dup/<src>/<new id> copies stage.json and the
    // stage's own files (pictures, models, sounds, thumb.png) into a new folder; the editor renames it afterwards.
    if (post && path.rfind("/api/cstage-dup/", 0) == 0) {
        auto parts = split(path.substr(16));
        if (parts.size() != 2 || !ValidId(parts[0]) || !ValidId(parts[1])) { *status = 400; *out = "bad id"; return true; }
        const std::wstring src = root + L"\\" + Widen(parts[0]), dst = root + L"\\" + Widen(parts[1]);
        if (GetFileAttributesW((src + L"\\stage.json").c_str()) == INVALID_FILE_ATTRIBUTES) { *status = 404; *out = "no stage"; return true; }
        if (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES) { *status = 409; *out = "that id is taken"; return true; }
        if (!CreateDirectoryW(dst.c_str(), nullptr)) { *status = 500; *out = "can't make the folder"; return true; }
        int n = 0;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((src + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                std::wstring w = fd.cFileName;
                std::string f(w.begin(), w.end());
                if ((f == "stage.json" || ValidFile(f) || ValidModel(f)) && CopyFileW((src + L"\\" + w).c_str(), (dst + L"\\" + w).c_str(), TRUE)) n++;
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        Logf("customstage: stage %s duplicated as %s (%d files)", parts[0].c_str(), parts[1].c_str(), n);
        *out = "ok";
        return true;
    }
    // Share packages (editor, future-work item 22): GET /api/cstage-files/<id> -> ["stage.json","a.png",...] (the stage's own files)
    if (get && path.rfind("/api/cstage-files/", 0) == 0) {
        const std::string id = path.substr(18);
        if (!ValidId(id)) { *status = 400; *out = "bad id"; return true; }
        const std::wstring dir = root + L"\\" + Widen(id);
        std::string j = "[";
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) { *status = 404; *out = "no stage"; return true; }
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring w = fd.cFileName;
            std::string f(w.begin(), w.end());
            if (!(f == "stage.json" || ValidFile(f) || ValidModel(f))) continue;
            j += std::string(j.size() > 1 ? "," : "") + "\"" + f + "\"";
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        *out = j + "]";
        *type = "application/json";
        return true;
    }    if (post && path.rfind("/api/cstage-del/", 0) == 0) {
        std::string id = path.substr(16);
        if (!ValidId(id)) { *status = 400; *out = "bad id"; return true; }
        const std::wstring dir = root + L"\\" + Widen(id);
        // only the stage's own files: stage.json and its PNG images (never anything else), then the folder
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                std::wstring w = fd.cFileName;
                std::string f(w.begin(), w.end());
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                if (f == "stage.json" || ValidFile(f) || ValidModel(f)) DeleteFileW((dir + L"\\" + w).c_str());
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        RemoveDirectoryW(dir.c_str());
        if (MatchStage() == id) SetMatchStage("");
        Logf("customstage: stage %s deleted", id.c_str());
        *out = "ok";
        return true;
    }
    return false;
}

// Custom tabs (TheSplitScreenGuy 2026-12-17; customstage.h TabId): names get ids once and keep them for the run.
namespace {
SRWLOCK g_tabLock = SRWLOCK_INIT;
char g_tabNames[kMaxTabs][24] = {};
volatile LONG g_tabSeeded = 0;
std::vector<std::string> g_tabOrder;   // tabs.json "order" (g_tabLock)
LONG g_tabOrderGen = -1, g_tabOrderList = -1;
volatile LONG g_tabFileGen = 0;        // bumped when the editor saves tabs.json
std::wstring TabsJson() { return g_gameDir + L"\\party_stages\\tabs.json"; }
std::string TabKey(const std::string& s) {   // trimmed, upper case, at most 20 characters
    size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    std::string k = a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    for (char& c : k) c = char(toupper(static_cast<unsigned char>(c)));
    if (k.size() > 20) k.resize(20);
    return k;
}
void SeedTabsLocked() {
    if (g_tabSeeded) return;
    static const char* const kSeed[] = {"MVC2", "X-MEN", "MSH", "XVSF", "MSHVSF", "MVC", "PUNISHER", "CUSTOM", "DANGER ROOM", "TEST"};
    for (int i = 0; i < 10; i++) strcpy_s(g_tabNames[i], kSeed[i]);
    g_tabNames[kTabReserved][0] = '\x01';   // FAVORITES: the selector's own, no stage names it
    g_tabSeeded = 1;
}
int FindTabLocked(const std::string& k) {
    for (int i = 0; i < kMaxTabs; i++) if (_stricmp(g_tabNames[i], k.c_str()) == 0) return i;
    return -1;
}
}  // namespace

int TabId(const std::string& name) {
    const std::string k = TabKey(name);
    if (k.empty()) return -1;
    AcquireSRWLockExclusive(&g_tabLock);
    SeedTabsLocked();
    int id = FindTabLocked(k);
    for (int i = kTabReserved + 1; i < kMaxTabs && id < 0; i++)
        if (!g_tabNames[i][0]) { strcpy_s(g_tabNames[i], k.c_str()); id = i; Logf("customstage: new stage tab \"%s\"", k.c_str()); }
    ReleaseSRWLockExclusive(&g_tabLock);
    return id;
}
const char* TabName(int id) {
    if (!g_tabSeeded) TabId("MVC2");
    return id >= 0 && id < kMaxTabs && id != kTabReserved ? g_tabNames[id] : "";
}
int UserTabOrder(uint64_t present, int* out) {
    AcquireSRWLockExclusive(&g_tabLock);
    SeedTabsLocked();
    const LONG fg = g_tabFileGen, lg = g_listGen;
    if (fg != g_tabOrderGen || lg != g_tabOrderList) {   // read tabs.json again (saved by the editor, or a new list)
        g_tabOrderGen = fg; g_tabOrderList = lg;
        g_tabOrder.clear();
        std::string text;
        JVal j;
        if (ReadFileAll(TabsJson(), &text) && ParseJson(text, &j))
            if (const JVal* o = j.get("order"); o && o->t == JVal::Arr)
                for (const JVal& t : o->a) if (t.t == JVal::Str) g_tabOrder.push_back(TabKey(t.s));
    }
    uint64_t left = present & ~((1ull << kTabMvc2) | (1ull << kTabCustom) | (1ull << kTabDangerRoom) | (1ull << kTabReserved));
    int n = 0;
    for (const auto& k : g_tabOrder) {
        const int id = FindTabLocked(k);
        if (id >= 0 && (left & (1ull << id))) { out[n++] = id; left &= ~(1ull << id); }
    }
    const int test = FindTabLocked("TEST");
    for (int i = 0; i < kMaxTabs; i++) if ((left & (1ull << i)) && i != test) out[n++] = i;   // new tabs: at the end
    if (test >= 0 && (left & (1ull << test))) out[n++] = test;                                // ... TEST last
    ReleaseSRWLockExclusive(&g_tabLock);
    return n;
}
// The editor's tab manager: GET /api/cstage-tabs -> tabs.json ({"order": [...]}); POST /api/cstage-tabs saves it.
bool TabsApi(bool get, bool post, const std::string& path, const std::string& body, int* status, std::string* out, const char** type) {
    if (path != "/api/cstage-tabs") return false;
    if (get) {
        if (!ReadFileAll(TabsJson(), out)) *out = "{\"order\":[]}";
        *type = "application/json";
        return true;
    }
    JVal j;
    if (!post || !ParseJson(body, &j) || j.t != JVal::Obj) { *status = 400; *out = "not valid json"; return true; }
    CreateDirectoryW((g_gameDir + L"\\party_stages").c_str(), nullptr);
    if (!WriteAt(TabsJson(), body, 0)) { *status = 500; *out = "write failed"; return true; }
    InterlockedIncrement(&g_tabFileGen);
    Logf("customstage: stage tab order saved");
    *out = "ok";
    return true;
}

bool PlatformsOn() {
    if (g_platOn < 0) {
        const auto& ini = input::IniPath();
        InterlockedExchange(&g_platOn, ini.empty() ? 1 : GetPrivateProfileIntW(L"clash", L"platforms", 1, ini.c_str()) ? 1 : 0);
    }
    return g_platOn != 0;
}
void SetPlatformsOn(bool on) {
    InterlockedExchange(&g_platOn, on ? 1 : 0);
    const auto& ini = input::IniPath();
    if (!ini.empty()) WritePrivateProfileStringW(L"clash", L"platforms", on ? L"1" : L"0", ini.c_str());
    Logf("customstage: Hero Clash platforms %s", on ? "ON" : "OFF");
}

}  // namespace customstage
