// Custom stages (TheSplitScreenGuy 2026-12-04/05; plan in NOTES.md "Custom stage editor (planned)").
//
// Files: <game>\party_stages\custom\<id>\stage.json + the images it names (PNG) + thumb.png (256 x 144, made by
// the editor). A custom stage is picked per match in the stage selector's CUSTOM tab (vsel / stageui): the game
// loads the stage it is built on (stage.json "base", default 0x0B Training) and, for that match only, the base
// stage's own scenery is dropped from every frame and the custom layers are drawn:
// textured planes standing in the stage's 3D world at a depth per layer (so the game's camera gives the
// parallax and the Hero Clash zoom works), a floor (perspective plane or flat strip; colour or tiled image)
// and a background colour. Layers with depth > 0 stand in front of the fighters (drawn right after them).
//
// stage.json: {"name", "base", "bg": "#rrggbb", "floor": {"style": "perspective"|"flat"|"none", "color",
//   "image", "tile"}, "layers": [{"name", "image", "depth" (-30..-1 behind, 1..10 in front), "x", "y"
//   (offset at the fighters' scale, y = bottom above the floor), "scale", "opacity" (0..1), "repeat",
//   "visible", "shadows" (fighter shadows: false / "wall" (projected onto it upright; true = "wall") / "floor" (the flat
//   floor's shadow seen through it: its picture's ground continues the floor)), "overFloor" (drawn after the floor),
//   "floorCut" (with overFloor, perspective floor: cut at the ground line at its own depth), "fxLight" (special-move
//   lights glow on it; drawn as a grid), "fade" (front layers: "none" |
//   "slight" | "full" when a fighter is behind - stored, not drawn yet), animation: "frames" (the image is a
//   sheet of equal frames), "cols" (frames per row; left to right, then down), "ms" ([time of each frame];
//   loops), auto-scroll: "scrollX" / "scrollY" (the fighters' pixels per second), "repeatY" (copies up / down),
//   "normalLights" (with normals: the most lights its relief takes, the strongest; 0 = all),
//   "gapX" (picture pixels of empty space between sideways copies: a small walker crossing a wide stretch), motion: "bob" (fighters' pixels), "bobT" (s), "bobPhase" (0..1), "angle" (deg), "spin" (deg/s); colour: "tint"
//   ("#rrggbb", multiplied), "bright" (0..1)}]}
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace customstage {

void SetDir(const std::wstring& gameDir);   // <game>; files under <game>\party_stages\custom
void SetLog(void (*log)(const char*));
// The custom stage of the coming / current match (set by the stage selector; empty = an MvC2 stage).
void SetMatchStage(const std::string& id, bool gameThread = true);   // (false = from the editor's thread: no "musicSync", the list isn't read there)
// Hero Clash "Platforms" setting (stage selector Y, party.ini [clash] platforms; TheSplitScreenGuy 2026-12-13): off = platform
// layers are not drawn and nobody stands on them. Other modes never use platforms (2026-12-21: their layers aren't drawn either - PlatformsHidden).
bool PlatformsOn();
void SetPlatformsOn(bool on);
// Danger Room PLATFORMS row (TheSplitScreenGuy 2026-12-19): 0 on, 1 off, 2 random per stage (-1 = the setting above). Used
// instead of PlatformsOn while a Danger Room is the match (Hero Clash).
void SetDangerPlatforms(int mode);
// Stage selector floor panel (2026-12-21): the floor (0 = floor 1) the match on stage id starts on; any other stage starts on floor 1.
void SetStartFloor(const std::string& id, int floor);
void SetDangerStartFloor(int mode);   // Danger Room START FLOOR: -1 off, 0 floor 1, 1 random (2026-12-21)
std::string MatchStage();
std::string MatchStageName();   // its name ("" = none)
// Hero Clash: the match stage's widest view in fighters' pixels (stage.json "maxWidth"; 0 = the usual 3x, 1920; up to 3200 = 5x)
float MatchMaxWidth();
float MatchMinWidth();   // ... its closest view ("minWidth"; 0 = the usual 1.7x, 1088)
// The stage's effects kit strength from its "gfx" trigger effects this frame, 0..1 (1 = as set; draw thread).
float GfxScale();
float GfxRed();
// Hero Clash: how far the camera and fighters may travel (stage.json "stageWidth", units, centred on x 0; 0 = only
// inside the widest view, the old fixed arena). Wider than the widest view = the camera pans like the arcade's.
float MatchStageWidth();
// ... its centre x (stage.json "stageCenter", 0 = x 0): the panning camera and the walls are centred on it
float MatchStageCenter();
void HoloFloorShow(float y, const float* spans, int n, float leftMs);   // the Danger Room's hologram floor over the gaps (x0, x1 each), gone in leftMs; n 0 = none
int MatchSpawnsOf(float* xy, int max, int floor);   // ... of floor n ("spawns" [x, y, floor])
int MatchSpawns(float* xy, int max);   // (Danger Room: of the stage it shows)   // the match stage's spawn points ("spawns" [[x, y], ...], 6 or more: P1..P6 start at the first six, 2026-12-26); 0 = none
// The applied custom stage's maxWidth / stageWidth (false: no custom stage applied for the match)
bool LiveLimits(float* mw, float* sw, float* sc = nullptr, float* nw = nullptr, bool* rise = nullptr);
bool MatchCameraRise();   // the match stage's "cameraRise" (party.cpp RiseWant)

// The custom stages for the selector (game thread). RefreshList starts reading them (names, bases, thumbnails)
// in the background; ListGen changes when a new list has arrived.
struct Entry { std::vector<uint8_t> spawnFloor; std::string id, name; int base = 0x0B; std::vector<uint32_t> thumb, thumbOn, thumbOff; std::string music; int plays = 0; uint64_t tabs = 0; float maxWidth = 0.f, stageWidth = 0.f, stageCenter = 0.f, minWidth = 0.f; std::vector<float> spawns; bool noFloor = false; bool noArcade = false; bool platAlways = false; float cueStart = 0.f, cueLoop = 0.f; bool camRise = false; bool floors = false, cycle = false; int traits = 0; std::vector<std::string> cycleList; int floorN = 1; std::vector<std::vector<uint32_t>> floorThumb, floorThumbOn, floorThumbOff; };   // floorN: floors (1 + its breaks); floorThumb[f]: floor f+1's picture (thumb_floor<f+1>.png, 256 x 144; [0] and missing ones empty = thumb; On / Off: _plat / _noplat, as thumbOn / thumbOff)   // floors: has a floorBreak; cycle: a Danger Room (playlist) stage   // thumb: 256 x 144 RGBA or empty; music: track file stem ("" = the base stage's); plays: kPlays*
// tabs: bit per tab id = the stage selector tabs it shows in; stage.json "tabs": ["X-MEN", "CUSTOM"]; missing = CUSTOM.
// Custom tabs (TheSplitScreenGuy 2026-12-17): any name is a tab; only MVC2 (id 0), CUSTOM (7) and the selector's FAVORITES
// (vsel::kTabFav, 10) are fixed. Other names get ids as they are first seen (X-MEN .. PUNISHER keep 1..6, DANGER ROOM 8,
// TEST 9, the rest 11..63), so an imported stage pack brings its own tab. Order: <game>\party_stages\tabs.json
// {"order": ["X-MEN", ...]} (editor tab manager); tabs not listed follow in id order, TEST last.
constexpr int kTabMvc2 = 0, kTabCustom = 7, kTabDangerRoom = 8, kTabReserved = 10, kMaxTabs = 64;   // (DANGER ROOM fixed too, TheSplitScreenGuy 2026-12-17)
int TabId(const std::string& name);   // registers a new name; -1 when the table is full or the name is empty
const char* TabName(int id);          // "" for an unknown id
int UserTabOrder(uint64_t present, int* out);   // the present tabs other than MVC2 / CUSTOM / DANGER ROOM, in the saved order
// Where a stage is offered (TheSplitScreenGuy 2026-12-08: hide stages that look broken in Hero Clash, or not nice in regular
// matches): custom stages' stage.json "plays": "both" | "regular" | "heroclash"; the MvC2 stages' in
// <game>\party_stages\plays.ini [plays] <hex id>=<n>. Regular = every party match that isn't Hero Clash
// (Versus, Simultaneous, Training).
// kPlaysHidden: MvC2 stages only, offered in no match (TheSplitScreenGuy 2026-12-16: when a decoded copy replaces it).
constexpr int kPlaysBoth = 0, kPlaysRegular = 1, kPlaysClash = 2, kPlaysHidden = 3;
inline bool PlaysIn(int plays, bool heroClash) { return plays != kPlaysHidden && (plays == kPlaysBoth || (plays == kPlaysClash) == heroClash); }
int BuiltinPlays(int stageId);   // kPlays* of an MvC2 stage (read again by RefreshList)
// The match stage's music (music::Track::file of a vanilla "s000" or custom track; "" = the base stage's own).
std::string MatchMusic();
bool DangerRoomActive();   // a Danger Room (playlist) stage is the match stage now
// The Danger Room screen's choice (vsel, TheSplitScreenGuy 2026-12-17): the stages to rotate through (kept if in the stage's own
// list; none left = all) and the time per stage (0 the stage's own, 1 random 10-30 s, else seconds). inOrder: one after the
// other as listed instead of shuffled (Entry::traits: drshared.h StageTraits, for the filters; 2026-12-24).
void SetCycleChoice(const std::vector<std::string>& ids, int secs, bool inOrder = false);
void RefreshList();
const std::vector<Entry>& List();
int ListGen();

// Game thread, per drawn match slot (with the shadow / atmos / hyperbg snapshots): stage id, hyper flag,
// loading / textures.
void TakeSnapshot(int slot, bool valid);

// Lighting and effects (2026-12-05): stage.json "lights" (stagelight objects, the Stage lights page's format) and
// "gfx": {"kit": "none"|"lava"|"pools"|"cave"|"sunset"|"sand"|"petals"|"storm"|"night"|"snow" (a built-in stage's
// atmosphere effects, atmos.cpp), and stagecfg's keys "fx", "fxStrength", "light", "lightStrength", "fighterLight",
// "rimStyle", "normalSmooth", "shade", "reflect" (-1 / missing = the global setting)}. While the stage is up they
// replace its base stage's lights (stagelight::SetOverride) and per-stage settings (stagecfg::SetCustom).
// FxStage: for the base stage id a custom stage stands in for, the stage whose effects to draw (-1 none); -2 = not a
// custom stage (use the stage's own).
int FxStage(int stage);

// Draw thread: replaces the base stage's draws with the custom layers. False = left as it is.
bool Rewrite(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes,
             int& outCount);

// Draw thread, after Rewrite for the same slot: the light the fighters' shadows take on a custom stage this frame
// (stage.json "shadow" and "shadow" trigger effects): L = the direction it travels (x right, y up, z towards the camera),
// dark = x the usual darkness. False = the usual light.
bool ShadowNow(int slot, float L[3], float* dark);
// ... its "wall" layers with a painted floor seam (layer "shadowFoot": a picture row, or "auto" = where its pixels end,
// column by column; TheSplitScreenGuy 2026-12-13). A wall's solid pixels as rectangles (picture texels: columns c0..c1, rows r0..r1
// counted from its bottom, ends exclusive), each with its column's seam row (sr: the lowest solid row there); the
// shadow lands only on them (see-through parts take none) and bends at sr. Seam steps: the columns with the same seam.
struct WallRect { int16_t c0, c1, r0, r1, sr; };
struct WallSeam { int16_t c0, c1, sr; };   // sr < 0: the column has no solid pixels
struct WallMask { int w = 0, h = 0; std::vector<WallRect> rects; std::vector<WallSeam> seams; };
// world: column c's left edge x = x0 + c tx (tx < 0: mirrored), row r's bottom y = y0 + r ty; z its depth.
// below: a fixed-row seam's painted floor under the seam takes the flat floor's shadow (auto: none, it is see-through).
struct ShadowWall { float z = 0, x0 = 0, tx = 1, y0 = 0, ty = 1; bool below = false; const WallMask* m = nullptr; };
// (m stays valid until the next Rewrite of the slot)
int WallsNow(int slot, ShadowWall* w, int max);
// Live reflections of the fighters (stage.json "reflection", future-work item 28) for this frame's stage; false = none.
struct Reflection { float amount = 0.f; uint32_t rgb = 0; float fade = 220.f, ripple = 0.f, squash = 1.f; };
bool ReflectNow(int slot, Reflection* r);

// Editor API (editsrv, server thread). Paths:
//   GET  /api/cstage                      -> {"match":"id","stages":[{"id","name"}]}
//   GET  /api/cstage/<id>                 -> stage.json
//   GET  /api/cstage/<id>/<file>          -> an image
//   POST /api/cstage/<id>                 -> body = stage.json (creates the folder); reloads if active
//   POST /api/cstage-up/<id>/<file>/<off> -> body = a piece of an image (offset 0 starts the file)
//   POST /api/cstage-delfile/<id>/<file>  -> removes one image
//   POST /api/cstage-del/<id>             -> removes the stage's folder (its stage.json + images only)
// Returns false when the path isn't one of these. *type is a MIME type for the body.
bool Api(bool get, bool post, const std::string& path, const std::string& body, int* status, std::string* out,
         const char** type);

}  // namespace customstage
