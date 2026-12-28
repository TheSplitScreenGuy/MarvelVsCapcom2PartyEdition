// Stage lights on the fighters (2026-11-25): each stage has a small list of lights that the fighter shaders
// (shaderfx.cpp: rim glow and normal-map modes) apply to the fighters.
//
// Light types:
//   key     a direction (sun, moon, ceiling lamps): x / y = screen direction towards the light (y down), depth =
//           how much it comes from behind (-1) or the front (+1)
//   point   a light at a stage position: x / y in stage units (x along the stage, y height above the floor, the
//           fighters' plane), depth = behind (-) / in front (+) of the fighters, radius = reach (stage units)
//   floor   light from below (lava, glowing water, a carpet...), between stage x x0 .. x1 (soft edges)
//   ambient the colour the fighters' shadow sides take on (normal-map mode)
// Each has colour, intensity and an animation (steady, pulse, flicker, blink, shimmer = water / caustics on
// floor lights, sweep = x swings by +-swing around its place).
//
// Built-in defaults per stage id (0x00..0x10); <game>\party_lights.json holds the player's versions of stages
// (the editor's Stage lights page writes it; a stage that isn't in the file uses its defaults). Read at start
// and whenever the editor saves.
//
// Positions are projected each frame through the stage camera recorded in the frame's own draw commands
// (Frame(), draw thread), so lights stay put with every camera move and the Hero Clash zoom.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace stagelight {

enum Type { kKey = 0, kPoint = 1, kFloor = 2, kAmbient = 3 };
enum Anim { kSteady = 0, kPulse = 1, kFlicker = 2, kBlink = 3, kShimmer = 4, kSweep = 5 };

struct Light {
    int type = kPoint;
    float x = 0.f, y = 0.f, depth = 0.f;   // key: x / y = direction; point: stage position
    float radius = 600.f;                  // point: reach in stage units
    float x0 = -2000.f, x1 = 2000.f;       // floor: stage x range
    float r = 1.f, g = 1.f, b = 1.f;       // colour
    float intensity = 1.f;
    int anim = kSteady;
    float speed = 1.f, phase = 0.f, swing = 0.f;
    float fade = 1.f;                      // Get(): the Abyss match's changes (SetFinalLook); 0 = the lamp is gone
    bool off = false;                      // switched off in the editor ("off": true): Get() returns it with intensity 0
};

constexpr int kMaxLights = 8;   // key / point / floor lights per stage (plus one ambient)

void SetLog(void (*log)(const char*));
void SetFile(const std::wstring& path);   // <game>\party_lights.json; read now
// Lights of a stage (defaults or the file's version). Empty = no stage lighting there.
std::vector<Light> Get(int stage);
bool HasLights(int stage);
void SetBold(bool on);
// The arcade's Abyss match on the real final stage (2026-12-26, TheSplitScreenGuy: "when Abyss 3 comes out, the stage turns red,
// but our green glowy effect is still there"). gone 0..1: the hall has fallen (its spheres and braziers fade out);
// red 0..1: the cave has turned red (the green pools, their glow, mist and bubbles follow). Eased by the caller.
void SetFinalLook(float gone, float red);
float FinalRed();
// Custom stages (customstage.cpp, 2026-12-05): while one stands in for stage `stage` (its base), Get(stage) returns
// its own lights (stage.json "lights", the same objects as party_lights.json). stage -1 = none.
void SetOverride(int stage, const std::vector<Light>& lights);
// Draw thread (customstage, lights following a layer): moves override light i (point: x / y) while `stage` is overridden.
void SetOverridePos(int stage, int i, float x, float y);
bool ParseLights(const std::string& stageJson, std::vector<Light>* out);   // rim glow style (from shaderfx::SetRimStyle): picks the lava default's colour

// Editor: every stage's lights as JSON ({"version":1,"stages":{"08":[...],...},"custom":["08",...]}), and saving
// the player's stages (only those listed in "stages" are written; the rest keep / go back to defaults).
std::string ReadJson();
bool WriteJson(const std::string& json, std::string* err);

// Draw thread: the frame's stage camera (projection + view), taken from its draw commands (after the Hero Clash
// zoom edited them). False if none.
void Frame(const uint8_t* buf, int bytes, int count, int stage);
// Draw thread: a stage point (x along the stage, y height, z depth 0 = the fighters' plane) -> NDC of the game
// picture, through the last Frame()'s camera. False if no camera.
bool Project(float x, float y, float z, float* ndcX, float* ndcY);
int FrameStage();   // the stage of the last Frame() (-1 = none)
// The same through a camera kept earlier (Camera() below). Any thread.
bool ProjectWith(const float cam[32], float x, float y, float z, float* ndcX, float* ndcY);
// Draw thread: the last Frame()'s camera as the kind-4 command data (projection + view, 32 floats). False if none.
bool Camera(float out[32]);

}  // namespace stagelight
