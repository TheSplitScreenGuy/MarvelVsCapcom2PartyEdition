// Stage music choice (TheSplitScreenGuy 2026-11-24): after the stage selector a music selector picks the fight's track -
// the stage's own, random (all / MvC2 / custom) or any single track: MvC2's own battle tracks or custom ones
// the player added in the editor (Music page).
//
// MvC2 side (RE 2026-11-24): the BGM is a stream bank sound\bgm\mvc2\snd_mvc2_bgm_org_all (STQR, 30 requests
// -> 23 Ogg Vorbis files nativeDX11x64\sound\bgm\mvc2\wav\*.sngw, 48 kHz stereo, LoopStart / LoopEnd tags).
// The fight's music request = the stage id: the versus game calls FUN_140609DF0(S+0x6D04) (stop + set the
// pending request DAT_140A69F0C), FUN_140609E30 then queues op 1 (play, b = request); op 0 = stop, op 2 =
// volume (b = 0..127, the game's fades). Requests 0..0x12 are battle music (variant stages share files).
// The sound queue FUN_14006B5D0 is already replaced by simul's HookSndQueue; its BGM filter (Filter) swaps
// the request of a battle-music play for the chosen vanilla track, or drops it and plays a custom WAV on an
// own XAudio2 voice at the game's music volume (sSound +0x33278 Total x +0x33280 BgmMasterVol x op-2 fade).
//
// Custom tracks: <game>\party_music\<id>.wav (PCM 16-bit, written by the editor) + tracks.txt, one line per
// track "id|gain|name" (gain = linear volume factor, the editor's slider).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace music {

void SetLog(void (*log)(const char*));
void SetDir(const std::wstring& gameDir);
void Install();            // hooks the sound queue (once)
// The fight's sound-effect volume (Total x the "Env" category, without the game's trim) as a linear gain. Any thread.
float EffectsGain();

struct Track {
    std::string name;      // shown in the selector / editor
    bool custom = false;
    int req = -1;          // vanilla: the BGM request id
    std::string file;      // vanilla: sngw file stem ("s000"); custom: id (file stem in party_music)
    float gain = 1.f;      // custom only
    // Selector tab (2026-12-09): 0 MvC2, 1..6 the collection's other games (their museum songs, played by MvC2's
    // own BGM stream through a borrowed bank entry - music.cpp CollPlay; file = the bank path stem), kGameCustom
    int game = 0;
    uint32_t size = 0, samples = 0;   // collection songs: the .sngw's bytes / total samples (48 kHz stereo)
};
enum : int { kGameCustom = 7, kGames = 8 };
// FAVORITES tab (TheSplitScreenGuy 2026-12-18, like the stage selector's): X on a song row stars / unstars it; the tab comes first in
// the music selector. Saved in <game>\party_music\favorites.ini ([favorites] songs=<Track::file>|...), read again on
// Reload (the editor's Music page writes the same file). kTabFav is a selector tab only, never a Track::game.
enum : int { kTabFav = kGames, kSelectorTabs = kGames + 1 };
// Selector entries: kDefault, kRandomAll, kRandomMvc2, [kRandomCustom if any custom], then every track.
// RandomOf(game) = "random within that tab" (kRandomMvc2 / kRandomCustom for those two, else kRandomGame0 - game).
enum : int { kDefault = -1, kRandomAll = -2, kRandomMvc2 = -3, kRandomCustom = -4, kDangerRoom = -5, kRandomFav = -6, kRandomGame0 = -10 };
// kDangerRoom (TheSplitScreenGuy 2026-12-17): random from the Danger Room music screen's songs (SetDangerRoomOff: the games and
// songs switched off, music::TabName / Track::file); none left = all.
void SetDangerRoomOff(const std::vector<std::string>& offGames, const std::vector<std::string>& offSongs, bool favOnly = false);
bool DangerRoomSongOn(const Track& t);
int RandomOf(int game);
const char* TabName(int game);         // "MVC2", "X-MEN", ..., "CUSTOM" (kTabFav: "* FAVORITES")
int Tabs(int* out);                    // the games that have tracks, in order -> count (out: room for kGames)
int SelectorTabs(int* out);            // the music selector's tabs: kTabFav, then Tabs (out: room for kSelectorTabs)
bool IsFavorite(int track);            // Tracks() index starred (game thread)
bool ToggleFavorite(int track);        // star / unstar (saves the file) -> now starred
int FavoriteCount();                   // starred tracks that exist
std::vector<int> Entries(int tab);     // the selector rows of one tab: kDefault, kRandomAll, RandomOf(tab), its tracks
void Reload();                         // re-reads tracks.txt (game thread: selector open, Tick after a request)
void RequestReload();                  // any thread (editor): the next Tick reloads
const std::vector<Track>& Tracks();    // vanilla first, then custom (game thread)
std::vector<Track> TracksCopy();       // any thread (editor server)
bool AnyCustom();
std::vector<int> Entries();            // selector rows: the special values above, then track indices
std::string EntryName(int entry);
// The fight's music (party Versus / Training only): set by the selector, kept for a same-characters
// rematch. kDefault = leave the game's track.
void Choose(int entry);
int Chosen();
// Party session where the selector runs (Party Edition Versus / Training, offline). Off: no swaps at all.
void SetEnabled(bool on);
// Game thread, every MvC2 step: pause detection for the custom voice; inMatch = a fight is loaded.
void Tick(bool inMatch);
// A stage's own song tied to the round clock (stage.json "musicSync": [start, loop], seconds of the file; TheSplitScreenGuy 2026-12-27,
// Tidebreak: "the song for that stage should have big moments around the times where the meteorites impact"). 0..start loops until
// the round begins, then the song plays from start on (file time = start + round time) and, at its end, from loop on for ever. After
// a pause it goes on where the round clock is (the stage triggers' clock runs on in the pause menu). file "" = no such song.
void SetCue(const std::string& file, double start, double loop);
void RoundStarted();          // the triggers' round clock started now (game thread; usually 0.01..0.5 s before the game asks for the song)
void RoundReset();            // ... and is stopped until the next round
void NoteCue(const char* what);   // log: where the song is and where the round clock is
const char* VanillaDir();              // "nativeDX11x64\\sound\\bgm\\mvc2\\wav" (relative to the game)
// Now playing (song banner at the start of a fight, TheSplitScreenGuy 2026-12-17, BlazBlue-style): NowSerial changes every time a
// new song starts in a fight (the stage's own, a chosen or a random one, a Danger Room change); NowName / NowGame
// (Track::game, for the tab label) describe it. Game thread.
uint32_t NowSerial();
std::string NowName();
int NowGame();
// Danger Room (TheSplitScreenGuy 2026-12-17): when the song ends a new random one starts (from the random pool chosen; STAGE
// DEFAULT -> RANDOM (ALL); a single chosen song keeps looping). Set every step by the caller.
void SetCycle(bool on);
// Danger Room music setting (TheSplitScreenGuy 2026-12-19): true = the song changes when the stage changes (StageChanged, from
// customstage's switch) and loops until then; false = when the song ends (as before).
void SetCycleOnStage(bool on);
void StageChanged();
void SetTestSongSecs(int secs);        // [debug] songSecs (tests): songs count as over after this many seconds
// [music] songBanner (editor Game settings): show the banner. Default on.
bool SongBanner();
void SetSongBanner(bool on);

}  // namespace music
