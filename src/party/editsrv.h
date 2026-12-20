// Local web server for the palette editor (127.0.0.1 only), running in the DLL while the game runs.
//   GET  /                       -> <editorDir>\index.html (and other static files in editorDir)
//   GET  /api/chars              -> JSON [{id, name, data, anim}] of characters whose files are available
//   GET  /api/file/<id>          -> raw game file (per-character files 0xD1..0x31E: data 0xD1+c, animations 0x10C+c,
//                                  box records 0x147+c, box shapes 0x182+c, attack data 0x1BD+c, ...)
//   GET  /api/sounds             -> JSON [{i, name, type, csize, size}]: MvC2 entries of game_5s.arc
//   GET  /api/sound/<i>          -> that entry's zlib-compressed bytes (the editor inflates them)
//   GET  /api/tiles             -> 2 x 8 x 512 bytes: tile-order tables (wide parts, then tall parts)
//   GET  /api/palettes/<ch>      -> JSON array of the saved custom palettes of character ch (hex id)
//   POST /api/palettes/<ch>/<n>  -> saves the request body (JSON) as <paletteDir>\<CH>\<n>.json
//   GET  /api/named/<ch>         -> JSON array of the named palettes (<paletteDir>\named\<CH>\*.json, read-only)
//   POST /api/delete/<ch>/<n>    -> deletes that palette
#pragma once
#include <string>

namespace editsrv {

constexpr int kPort = 8765;

// party_editor.exe: the server runs without the game (GET /api/mode says so). Call before Start.
void SetOffline(bool on);

// Open editor tabs (offline only): each tab pings GET /api/tab/ping/<id> every 15 s and sends POST /api/tab/bye/<id>
// when it closes. Returns how many tabs count as open now (closed = bye'd, or no ping for `silentMs`);
// *everSeen = some tab has pinged since the start.
int OpenTabs(unsigned silentMs, bool* everSeen);

// Starts the server thread (once). log may be called from the server thread. In the DLL also the offline editor's
// cache writer (<game>\party_cache\editor, once per cache version, when MvC2's files are loaded).
void Start(const std::wstring& editorDir, const std::wstring& paletteDir, void (*log)(const char*));

// Opens the editor in the default browser.
void OpenInBrowser();

}  // namespace editsrv
