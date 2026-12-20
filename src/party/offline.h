// party_editor.exe (offline editor): shared bits of offline_stubs.cpp / offline_main.cpp.
#pragma once
#include <string>

namespace offline {
extern std::wstring g_game;    // the game folder (party_editor.exe sits in it)
extern std::wstring g_cache;   // <game>\party_cache\editor (written by the DLL: editsrv WriteCache)
int Ini(const wchar_t* sec, const wchar_t* key, int def);   // party.ini
bool ReadAll(const std::wstring& p, std::string* out);
}  // namespace offline
