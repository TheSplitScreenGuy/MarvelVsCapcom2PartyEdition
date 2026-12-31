// Controllers screen (Party Edition, after the Versus / Training Settings list): every joined controller
// is placed on Team 1, Team 2 or in the middle (not playing). Team 1 slot k = player 1 + 2k (1P 3P 5P),
// Team 2 slot k = player 2 + 2k (2P 4P 6P); in Simultaneous, slot k of both teams fight on screen k.
// Drawn with menuovl on top of the collection's menu; runs from the Mode popup's update (selgame.cpp).
#pragma once

namespace assign {

void SetLog(void (*log)(const char*));
// team1 / team2 = slots per team (the Players setting), simul = Simultaneous (show the screens),
// training = opened from Training (title only). clash = Hero Clash: six separate fighter seats (1P..6P,
// no teams), LB / RB set how many fight (2..6, selgame::SetClashFighters), empty seats = CPU.
// boss = Boss Clash (with clash): five seats on the left (1P 3P 4P 5P 6P), the boss's one on the right (2P); empty = CPU, the boss too.
// arcade = Party Edition Arcade (TheSplitScreenGuy 2026-12-19): team2 = 0, Team 2 is the arcade's CPU team (nobody can sit
// there); brawl = its Match is Team Brawl (subtitle only).
void Open(int team1, int team2, bool simul, bool training, bool clash = false, bool teamPlay = false,
          bool arcade = false, bool brawl = false, bool boss = false);
// Every frame while open: 0 = stay, 1 = P1 pressed Start (assignment applied), -1 = back to the settings.
int  Update();
void Close();
bool IsOpen();
// The settings list was left (or a new popup opened): the next Open starts from the saved assignment
// instead of the arrangement kept after Back.
void Forget();

// Buttons page (future-work item 19): one controller's own button layout (input::SetOwnLayout). Opened by
// Select (pressed and let go alone) on the Controllers screen, or on any seated pad while the pause menu is open.
bool OpenButtons(const char* key);   // false = no such controller
bool ButtonsOpen();
void ButtonsUpdate();                // every frame while open: runs + draws it; Start saves, B cancels, Y = tab
// Pause menu hook, every frame: watches for Select; true = the page is open (or its closing press is still
// held) and the pause menu must not update this frame.
bool PauseButtonsWatch();
// Players 3-6 open the pause menu with Start (party.cpp): their page opens once the menu takes input.
void OpenButtonsInPause(const char* key);

}  // namespace assign
