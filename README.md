> **Made with AI:** all of this mod's code was written by **Claude Code**, Anthropic's AI coding tool. The mod was
> directed, designed and tested by **TheSplitScreenGuy**.

# Marvel Vs. Capcom 2: Party Edition

**[Join the Discord](https://discord.gg/bT2afdbZyk)** for help, bug reports and sharing your stages and skins.

[![Watch the Party Edition video on YouTube](docs/images/video.jpg)](https://www.youtube.com/watch?v=bCARFf_5aVA)

A fan mod for **MARVEL vs. CAPCOM Fighting Collection: Arcade Classics** (Steam) that turns Marvel vs. Capcom 2
into a party game for up to **six players**.

The mod adds a new entry to the collection's Select Game screen, **Marvel Vs. Capcom 2: Party Edition**. The normal
Marvel vs. Capcom 2 entry stays exactly as it was.

![Six heroes fighting in Hero Clash on Steelrise, falling through the floors as they break](docs/images/hero-clash.gif)

> **You need your own copy of MARVEL vs. CAPCOM Fighting Collection on Steam.** This repository contains no game
> files, and the mod does not include any. Everything it rebuilds (stages, sprites, music) comes from the copy of the
> game on your own PC. (The screenshots in the editor's guide show the game running with the mod.)

## Features

- **Up to six players**, each on their own controller. Teams from 1 vs 1 up to 3 vs 3, including uneven ones like
  1 vs 2 or 2 vs 3. An optional Ratio setting gives the smaller team more health, in Arcade too.
- **Hero Clash:** a free-for-all where up to six heroes fight on one big stage, with a zooming camera and, if you
  like, several lives each.
- **Boss Clash:** one boss with super armor against up to five challengers. The boss can be a player or the computer,
  up to three times the normal size, and a hyper combo shatters the armor.
- **Team Play:** two teams, with everyone on screen at once and no tagging.
- **Simultaneous:** every pair of players fights its own match at the same time, in split screen or across two
  monitors.
- **Tournaments:** six fighters, one champion. **Knockout** has an animated bracket and an optional losers bracket;
  in **Round Robin** everyone fights everyone for points. Run three fights at once or one at a time, with 1 to 3
  heroes each. The computer plays the empty slots.
- **Presets:** saved teams, bosses and challengers you load at character select with one button.
- **Custom stages:** new stages made for the mod, stages from the collection's other games rebuilt for MvC2, and
  your own. **The new stages and their art were created using AI. They are optional:** untick them in the installer
  if you don't want them.
- **Skins:** recolour the fighters, redraw their sprites, and give them new art and voices.
- **Music:** pick the song after the stage, add your own songs, or play songs from the other games in the collection.
- **The Party Editor:** the mod's own editor for all of the above. It runs in your web browser and works with or
  without the game running.

<table>
<tr>
<td width="50%"><img src="src/editor/guide/game-team-play.jpg" alt="A Team Play match with everyone on screen"><br><b>Team Play</b></td>
<td width="50%"><img src="src/editor/guide/game-simultaneous.jpg" alt="Several matches at once in split screen"><br><b>Simultaneous</b></td>
</tr>
<tr>
<td width="50%"><img src="src/editor/guide/game-stage-selector.jpg" alt="The stage selector with its tabs"><br><b>Stage selector</b></td>
<td width="50%"><img src="src/editor/guide/game-music-selector.jpg" alt="The music selector"><br><b>Music selector</b></td>
</tr>
</table>

### Boss Clash

One giant boss with super armor against up to five challengers. Land a hyper combo to shatter the armor.

![Five X-Men fighting a giant Sentinel in Boss Clash](docs/images/boss-clash.gif)

### Tournaments

<table>
<tr>
<td width="50%"><img src="docs/images/knockout.gif" alt="A Knockout tournament: three fights at once, the bracket filling in and the champion"><br><b>Knockout</b></td>
<td width="50%"><img src="docs/images/round-robin.gif" alt="A Round Robin tournament: three fights at once, the standings and the champion"><br><b>Round Robin</b></td>
</tr>
</table>

### Custom stages

A few of the more than 70 new stages. They were created using AI and are an optional part of the install.

![A tour of eight of the new stages](docs/images/stages.gif)

![Twelve of the new stages with their names](docs/images/stages-grid.jpg)

### The Party Editor

Build your own stages from pictures and 3D models, with lights, effects and events, and see them move as you work.

![The stage editor with Club Hotfoot open: its layers, stage settings, 3D view and triggers](docs/images/editor.gif)

Recolour the fighters and redraw their sprites:

![The sprite editor](src/editor/guide/sprite-simple.jpg)

The Party Edition is for **local play only**. It is offered from the collection's offline menus, not from Online Play.

## Installing

Download the installer from the mod's official release page (GitHub Releases or Nexus Mods).

**Windows**

1. Close the game and the Party Editor if they are open.
2. Run `MvC2PartySetup.exe`. It finds the Fighting Collection through Steam by itself. If it can't, press
   **Browse...** and pick the folder that contains `MarvelVsCapcomFightingCollection.exe`.
3. Tick the parts you want (stage sets, named palettes, a desktop shortcut) and press **Install**.
4. Start the game from Steam and pick **Party Edition** on the Select Game screen.

<img src="src/editor/guide/installer.jpg" alt="The installer, with a tick box for each optional part" width="500">

When you start the installer it looks for a newer version on GitHub. If there is one, it shows what's new and can
download it for you.

You can run the installer again at any time to add parts or to uninstall. Your skins, music and settings are never
touched by an install.

> **Uninstalling removes everything, your own work included:** the stages, skins, music, presets and settings you made
> (every `party_*` folder and file in the game folder, and `party.ini`). It can't be undone, so copy what you want to
> keep first.

**Steam Deck / Linux**

1. In Desktop Mode, copy `MvC2PartySetup-SteamDeck` to the Deck and make it runnable: right-click it > **Properties** >
   **Permissions** > tick **Is executable**.
2. Double-click it, tick the parts you want and press **Install**. It installs the same files as the Windows installer.
3. In Steam, right-click the game > **Properties** > **Compatibility**, tick **Force the use of a specific Steam Play
   compatibility tool** and pick **Proton Experimental**.
4. In the same window, open **General** and enter exactly this under **Launch Options**:
   `WINEDLLOVERRIDES="xinput1_3=n,b;dinput8=n,b" %command%`

To open the editor on the Deck, start the game in **Desktop Mode** and go to `http://127.0.0.1:8765` in a web browser (or press **F11** in the game, with a keyboard). The offline Party Editor (`party_editor.exe`) is for Windows only.

The full guide, page by page, is built into the Party Editor (the **Guide** button).

## Building from source

The release installers include the mod's custom stages. This repository has the code, the editor and the tools, but
not the stages (see [What's not in this repository](#whats-not-in-this-repository)).

**You need**

- Windows 10 or 11 and your own copy of the game.
- Visual Studio 2019 (Community is fine) with the C++ desktop workload and the Windows 10 SDK (10.0.18362, for
  `fxc.exe`). The paths are set at the top of `src\party\build.ps1`.
- Python 3 with `numpy`, `Pillow` and `capstone`, for the tools and the installer build.
- [Zig](https://ziglang.org/) 0.17, only for the Steam Deck / Linux installer.

**Build the mod**

```powershell
powershell -ExecutionPolicy Bypass -File src\party\build.ps1
```

This builds `build\xinput1_3.dll` (the mod), `build\dinput8.dll` (its early loader) and `build\party_editor.exe`
(the offline editor). Add `-Install` to copy them into the game folder (close the game first).

**Build the installers**

```powershell
powershell -ExecutionPolicy Bypass -File src\tools\makeinstaller.ps1
```

This makes `build\MvC2PartySetup.exe` and `build\MvC2PartySetup-SteamDeck`.

**Finding the game folder**

The scripts find the game through Steam. To use a different folder, set the `MVC2_GAME` environment variable to the
Fighting Collection's folder. Tools that make backups write them to `backups\` in the project, or to the folder in
`MVC2_BACKUP` if you set it.

## Project layout

| Folder | What it is |
|---|---|
| `src/party` | The mod itself (`xinput1_3.dll`): game hooks, the six-player modes, stages, skins, music and the editor server |
| `src/early` | The early loader (`dinput8.dll`) |
| `src/editor` | The Party Editor (HTML / JavaScript) and its guide |
| `src/installer` | The Windows and Steam Deck / Linux installers |
| `src/monitor` | Pictures for the second-monitor screen |
| `src/tools` | The installer build scripts and the tools they use (stage recipes, palettes, menu art) |
| `src/tools/guide` | The editor's Guide articles; `build-guide.ps1` puts them into `src/editor/index.html` |
| `docs` | Guides for making stages and notes for the editor guide |

## What's not in this repository

- **Game files:** no game data, sprites, music or anything extracted from the game, except what can be seen in the
  screenshots of the editor's guide. The installer rebuilds what it needs from your own copy.
- **The custom stages and their generator scripts:** these ship in the release installers only.
- **Some artwork:** the Abyss boss winner pictures ship in the release installers only.

## Credits

Developed with **Claude Code** (Anthropic's AI coding tool), directed, designed and tested by **TheSplitScreenGuy**.
Some sprite art was made with Gemini, and some music with ACE-Step.

## License

**Source available, not open source.** You may read the code, build it, use it yourself, make changes for your own
use, and fork it on GitHub to send pull requests. You may **not** re-upload the mod or its files elsewhere, publish
modified versions, sell it, or reuse its assets without written permission. Stages, skins and other things you make
with the editor are yours.

See [LICENSE](LICENSE) for the full terms. Parts made by others (fonts, decompression code, the Linux C library) keep
their own licenses: see [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt).

## Disclaimer

This is an unofficial fan project. It is not affiliated with, endorsed by or sponsored by Capcom, Marvel or Valve.
MARVEL vs. CAPCOM, Marvel vs. Capcom 2 and all related characters, names and art belong to their owners.
