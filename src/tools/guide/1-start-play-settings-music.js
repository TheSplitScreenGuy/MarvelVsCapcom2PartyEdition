GUIDE_PARTS.push(...[
  // ------------------------------------------------------------------ Getting started
  { s: "Getting started", t: "What is MvC2 Party Edition?", k: "about overview mod six players 6 party hero clash team play intro introduction what features",
    b: `<p><b>MvC2 Party Edition</b> is a fan mod for MARVEL vs. CAPCOM Fighting Collection: Arcade Classics. It adds a new entry to the collection's <b>Select Game</b> screen, <b>Marvel Vs. Capcom 2: Party Edition</b>, that turns Marvel vs. Capcom 2 into a party game for up to six players. The normal Marvel vs. Capcom 2 entry stays exactly as it was.</p>
<p>What you get:</p>
<ul>
<li><b>Up to six players</b>, each on their own controller. Teams of 1 vs 1 up to 3 vs 3, and uneven ones like 1 vs 2 or 2 vs 3.</li>
<li><b>Hero Clash</b>: a free-for-all where up to six heroes fight on one big stage, with a zooming camera and, if you like, several <b>lives</b> each.</li>
<li><b>Team Play</b>: two teams, everyone on screen at once, no tagging.</li>
<li><b>Simultaneous</b>: every pair of players fights its own match at the same time, in split screen or across <b>two monitors</b>.</li>
<li><b>Presets</b>: saved teams you load at character select with one button.</li>
<li><b>Custom stages</b>: new stages built for the mod, stages rebuilt from the collection's other games, and your own.</li>
<li><b>Skins</b>: recolour the fighters, redraw their sprites, give them new art and voices.</li>
<li><b>Music</b>: pick the song after the stage, add your own songs, or play songs from the other games in the collection.</li>
</ul>
<p>All of this is set up in the <b>Party Editor</b>, the mod's own editor. It runs in your web browser and works with or without the game running. This guide explains the editor page by page, and the things you meet while playing.</p>
<p>The Party Edition is for local play: it is offered from the collection's offline menus, not from Online Play.</p>` },

  { s: "Getting started", t: "Installing with MvC2PartySetup.exe", k: "install setup installer exe steam folder browse options stages cards shortcut named palettes example test",
    b: `<p>The mod comes as one program, <b>MvC2PartySetup.exe</b>. It finds the Fighting Collection through Steam by itself.</p>
<ol>
<li>Close the game and the Party Editor if they are open. The installer refuses to install while the game runs.</li>
<li>Start <b>MvC2PartySetup.exe</b>. If it says it couldn't find the game, press <b>Browse...</b> and pick the Fighting Collection's folder (the one with MarvelVsCapcomFightingCollection.exe).</li>
<li>Under <b>CHOOSE WHAT TO INSTALL</b>, tick the parts you want (see below).</li>
<li>Press <b>Install</b> and wait for the log to say it's done.</li>
<li>Start the game from Steam and pick <b>Party Edition</b> on the Select Game screen.</li>
</ol>
<h4>Always installed</h4>
<p>The mod itself, the Party Editor, and the 17 MvC2 stages rebuilt as custom stages from your own copy of the game. They take the place of the game's own stages on the stage selector's MVC2 tab.</p>
<h4>Options</h4>
<ul>
<li><b>Party Edition stages</b>: the mod's own stages (Club Hotfoot, Undercity Nine, Tollforge Deep, Glitchlight Arcade, Titan and more).</li>
<li><b>Children of the Atom</b>, <b>Marvel Super Heroes</b>, <b>X-Men vs. Street Fighter</b>, <b>MSH vs. Street Fighter</b>, <b>Marvel vs. Capcom</b>: those games' stages, rebuilt for MvC2. Each set gets its own tab on the stage selector.</li>
<li><b>Example stages</b>: small stages that show off single stage features. They go in their own <b>TEST</b> tab.</li>
<li><b>Named palettes</b>: about 30 ready-made colour schemes for every character, picked by name on the select screen after your own skins.</li>
<li><b>Extra music tracks</b>: original songs that no stage uses. You can pick them for any stage.</li>
<li><b>Desktop shortcut</b>: a <b>MvC2 Party Editor</b> shortcut on your desktop.</li>
<li><b>Replace stages I already have</b>: off by default. See the next article.</li>
</ul>
<p>Your skins, music and settings are never touched by an install.</p>` },

  { s: "Getting started", t: "Installing on the Steam Deck", k: "steam deck linux install proton launch options dinput8 xinput1_3 experimental compatibility desktop mode executable konsole MvC2PartySetup-SteamDeck",
    b: `<p>The Steam Deck (or any Linux PC) has its own installer, <b>MvC2PartySetup-SteamDeck</b>. It installs the same files as the Windows one.</p>
<ol>
<li>Switch the Deck to <b>Desktop Mode</b> and copy the installer to it, for example into Downloads.</li>
<li>Right-click it, choose <b>Properties</b>, then <b>Permissions</b>, and tick <b>Is executable</b>.</li>
<li>Double-click it, tick the parts you want and press <b>Install</b>.</li>
<li>In Steam, right-click the game and choose <b>Properties</b>, then <b>Compatibility</b>. Tick <b>Force the use of a specific Steam Play compatibility tool</b> and pick <b>Proton Experimental</b>.</li>
<li>In the same window, open <b>General</b>. Under <b>Launch Options</b>, enter exactly: <code>WINEDLLOVERRIDES="xinput1_3=n,b;dinput8=n,b" %command%</code></li>
</ol>
<p>Without the launch option the game starts without the mod. With another Proton version, controllers can be missing or show up twice.</p>
<p>To open the editor on the Deck, start the game in <b>Desktop Mode</b>, open a web browser and go to <code>http://127.0.0.1:8765</code>. With a keyboard, <kbd>F11</kbd> in the game opens it too. The offline Party Editor (<b>party_editor.exe</b>) is for Windows only.</p>` },

  { s: "Getting started", t: "Reinstalling, replacing stages and uninstalling", k: "update new version download github reinstall replace backup replaced folder uninstall remove keep content party_stages",
    b: `<p>You can run <b>MvC2PartySetup.exe</b> again at any time, for example to add a stage set you skipped the first time.</p>
<h4>New versions</h4>
<p>When you start the installer, it looks on GitHub for a newer version of the mod. If there is one, it shows what's new. Press <b>Download</b> to get it: the new installer opens by itself when it's ready. Press <b>Not now</b> to go on with the one you have. Without internet it just installs its own version.</p>
<h4>Stages you already have</h4>
<p>By default the installer <b>keeps</b> every stage that is already in your game folder, even if the installer has a newer version of it. That way a stage you changed in the editor is never overwritten.</p>
<p>To get the installer's versions instead, tick <b>Replace stages I already have</b> before pressing <b>Install</b>. Your old copies are not deleted: they are moved to <code>party_stages\\replaced\\</code> in the game folder, in a folder named after today's date. The log says how many stages were replaced and where they went. To get an old copy back, move its folder from there back into <code>party_stages\\custom</code>.</p>
<h4>Uninstalling</h4>
<ol>
<li>Close the game and the Party Editor.</li>
<li>Start <b>MvC2PartySetup.exe</b> and press <b>Uninstall</b>, then confirm.</li>
</ol>
<p>This removes everything the mod added: its program files, the desktop shortcut and <b>all your own content</b> (your stages, skins, music, presets and settings: the <code>party_</code> folders and <code>party.ini</code> in the game folder). It also puts the game's own menu file back. This can't be undone, so copy those folders somewhere safe first if you want to keep your work.</p>` },

  { s: "Getting started", t: "Opening the Party Editor", k: "open start launch editor browser party_editor.exe shortcut tray icon offline f11 first time 127.0.0.1 8765 quit",
    b: `<p>The Party Editor runs in your web browser. There are two ways to open it.</p>
<h4>With the game running</h4>
<p>While the game is running with the mod, press <kbd>F11</kbd> in the game. The editor opens in your browser. Saves you make now show in the game right away, and the editor can work with the match in progress (for example, loading the stage you are editing into it).</p>
<h4>Without the game</h4>
<ol>
<li>Double-click the <b>MvC2 Party Editor</b> desktop shortcut, or <b>party_editor.exe</b> in the game folder.</li>
<li>The editor opens in your browser, and a small icon appears in the system tray. Click it to open the editor again; right-click it for <b>Open the editor</b> and <b>Quit (offline editor)</b>.</li>
</ol>
<p>The very first time, the editor needs Marvel vs. Capcom 2 to run once with the mod, so it can copy the game data it uses. If that hasn't happened yet it asks to start the game for you: say yes and pick MARVEL vs. CAPCOM 2 in the collection. After that it works without the game.</p>
<p>Good to know:</p>
<ul>
<li>When the editor runs without the game, an <b>Offline</b> badge shows at the bottom of the left menu. Everything you save is kept, and the game uses it the next time it starts.</li>
<li>The offline editor quits by itself a few seconds after you close its last browser tab, and when you start the game (the game's own editor takes over).</li>
<li>If you start it while it is already running, it asks: <b>Yes</b> closes the running one and starts fresh (open tabs reconnect), <b>No</b> just opens the one that is running.</li>
<li>The editor's address is <code>http://127.0.0.1:8765</code>. It only runs on your own PC.</li>
</ul>` },

  { s: "Getting started", t: "Finding your way around the editor", k: "steam deck touch touchscreen small screen hold shift layout menu sidebar left fold unfold backtick character list filter pages navigation mute game sound about credits",
    b: `<p>The editor has a menu on the left and the page you picked in the middle.</p>
<h4>The left menu</h4>
<ul>
<li><b>Characters</b> (opens to show its pages): <b>Sprite editor</b> (colours, skins, pixel edits), <b>Moves</b> (every move with its hit and hurt boxes), <b>Sounds</b> (voice clips and sound effects) and <b>Character art</b> (VERSUS hexagon, winner portrait, life-bar icon, name plate).</li>
<li><b>Music</b>: listen to the game's songs and add your own.</li>
<li><b>Stages</b>: <b>Stage editor</b> (your custom stages) and <b>Danger Room</b> (the stages the Danger Room switches between).</li>
<li><b>Presets</b>: saved teams for character select.</li>
<li><b>Controls</b>: every player's buttons, with presets you can name.</li>
<li><b>Game settings</b>: settings for the whole mod.</li>
</ul>
<p>At the bottom: <b>About &amp; credits</b>, and, while the game runs, a <b>Game sound on</b> / <b>Game muted</b> button that mutes the game's music and sounds while you work. Without the game you see the <b>Offline</b> badge there instead.</p>
<p>Press the <b>«</b> button at the top of the menu, or the <kbd>&#96;</kbd> key (left of <kbd>1</kbd>), to fold the menu down to icons and give the page more room. Press it again to unfold it. The editor remembers your choice.</p>
<h4>The character list</h4>
<p>On the Characters pages, a list of every character sits next to the menu. Type in <b>Filter characters</b> to find one quickly, then click it to open it on the current page.</p>
<h4>Steam Deck and touchscreens</h4>
<ul>
<li>On a screen the size of the Deck's, the editor makes its panels smaller so the picture you work on stays big. Press <b>«</b> to fold the menu for even more room. In the Stage editor, the <b>⛶</b> button hides everything around the stage. In the Sprite editor, the small arrows beside <b>Frames</b> and the animation list fold them away, and both hide while <b>Edit pixels</b> is on (use <b>◀ ▶</b> to change frames).</li>
<li>On a touchscreen, buttons and tick boxes are bigger. Drag with one finger to draw or move things. In the sprite view, drag with two fingers to move the view.</li>
<li><b>Hold Shift</b> (left menu, touchscreens only) stands in for the <kbd>Shift</kbd> key. While it is on, taps select several colours or layers, and dragging in the stage view moves the selected layer. Tap it again to turn it off.</li>
<li>To type in Desktop Mode, press the <b>Steam</b> button and <b>X</b> together to open the Deck's keyboard.</li>
</ul>
<h4>Tips everywhere</h4>
<p>Almost every button and setting has a tooltip: rest the mouse on it for a short explanation.</p>` },

  { s: "Getting started", t: "Saving: how your changes reach the game", k: "save saving apply changes game next match next start offline files party.ini where stored",
    b: `<p>Different parts of the editor save in slightly different ways. In short:</p>
<ul>
<li><b>Game settings</b>, <b>Presets</b>, <b>Music</b> and <b>Danger Room</b>: there is no separate save step for most of these. Game settings, presets and song changes are saved the moment you change them; the Danger Room page saves when you press <b>Confirm</b>. Game settings apply right away, even to a game in progress. Presets are used from the next character select.</li>
<li><b>Stage editor</b>: press <b>Save</b> (or <kbd>Ctrl</kbd>+<kbd>S</kbd>). <b>● Unsaved changes</b> shows when there is something to save. If a match is running on that stage, your saves show there straight away; <b>▶ Load in match</b> puts the stage you're editing into the running match.</li>
<li><b>Skins</b>: saved from the Sprite editor's Skins panel. They show up on the select screen.</li>
<li><b>Hit and hurt boxes</b> (Moves page): <b>Save boxes</b>; the game uses them from the next match.</li>
</ul>
<h4>Without the game</h4>
<p>In the offline editor, everything is saved to the same files, and the game picks it all up the next time it starts.</p>
<h4>Where your things live</h4>
<p>All of it is in the game folder: settings in <code>party.ini</code>, presets in <code>party_presets.json</code>, skins in <code>party_palettes</code>, your songs in <code>party_music</code> and stages in <code>party_stages\\custom</code>. Uninstalling the mod deletes these too, so copy them somewhere safe first. They are also what you back up if you want a copy of your work.</p>` },

  // ------------------------------------------------------------------ Playing the Party Edition
  { s: "Playing the Party Edition", t: "Starting a Party Edition game", k: "play start versus settings training select game players match assist calls heroes per player screens cpu opponents controllers modes overview",
    b: `<p>Start the game from Steam, go into the collection's offline menus and pick <b>Party Edition</b> on the <b>Select Game</b> screen. Then choose <b>Versus</b> (or <b>Training</b>). Instead of the usual popup you get the <b>Versus Settings</b> list (<b>Training Settings</b> from Training). Each row only depends on the rows above it:</p>
<ul>
<li><b>Players</b>: <b>1 vs 1</b>, <b>2 vs 2</b>, <b>3 vs 3</b>, <b>Hero Clash</b> (free-for-all), <b>Boss Clash</b> (one boss against up to five), <b>Tournament</b> (six fighters, one champion), <b>1 vs 2</b>, <b>1 vs 3</b> or <b>2 vs 3</b>.</li>
<li><b>Match</b>: <b>Tag Team</b> (one classic tag-team match), <b>Simultaneous</b> (every pair of players fights its own match at the same time) or <b>Team Play</b> (everyone on screen at once, two teams, no tagging).</li>
<li><b>Assist Calls</b>: <b>On-screen Player</b> (the player on screen calls every assist) or <b>Each Player</b> (off-screen teammates call their own assist: A = alpha, B = beta, Y = gamma on the default buttons, which are LK / HK / HP).</li>
<li><b>Heroes per Player</b>: 1, 2 or 3 heroes each.</li>
<li><b>Screens</b> (Simultaneous): <b>1 Monitor</b> (split screen) or <b>2 Monitors</b>.</li>
<li><b>Format</b>, <b>Matches</b>, <b>Teams</b> and <b>Losers Bracket</b> (Tournament only): see "Tournaments: Knockout and Round Robin" below.</li>
<li><b>CPU Opponents</b>: <b>Player Picked</b> (a player picks the CPU fighters' characters and skins) or <b>Random</b>.</li>
<li><b>Lives</b> (Hero Clash only): 1 to 5 lives.</li>
<li><b>Ratio</b> (uneven teams: 1 vs 2, 1 vs 3, 2 vs 3): <b>Off</b>, or <b>Auto</b> to give the smaller team more health. See "Ratio" below.</li>
<li><b>Timer</b>: <b>Normal</b>, or <b>Infinite</b> to keep the round timer at 99, so a fight only ends with a K.O.</li>
</ul>
<p>A greyed row has nothing to choose for the current setup. Each row shows a short help line for the value you're on.</p>
<p>Next comes the <b>Controllers</b> screen, where every player joins with their own controller and takes a seat. Empty seats are played by the CPU. After that: character select, the stage selector and the music selector, then the fight.</p>` },

  { s: "Playing the Party Edition", t: "Ratio: more health for the smaller team", k: "arcade ratio uneven handicap health 1 vs 2 1 vs 3 2 vs 3 fair balance team x2 x3 x1.5",
    b: `<p>One hero against a team of three usually loses. Set <b>Ratio</b> to <b>Auto</b> in the Versus Settings and the smaller team's health is worth more:</p>
<ul>
<li><b>1 vs 2</b>: the lone hero has 2 times the health.</li>
<li><b>1 vs 3</b>: the lone hero has 3 times the health.</li>
<li><b>2 vs 3</b>: each hero of the smaller team has 1.5 times the health.</li>
</ul>
<p>The health bar looks the same, it just goes down more slowly. A small <b>HEALTH x3</b> tag under the bar shows it is on; in Team Play the <b>x3</b> is on the player cards. If time runs out, the extra health counts too.</p>
<p>The row only shows up for uneven teams with Match on <b>Tag Team</b> or <b>Team Play</b>, and starts on <b>Off</b>. It works in Training as well.</p>
<p><b>Arcade</b> has its own <b>Ratio</b> row in the Arcade Settings, for a team of 1 or 2 heroes: 1 hero gets 3 times the health, 2 heroes get 1.5 times each. The CPU team keeps its normal health.</p>` },

  { s: "Playing the Party Edition", t: "Hero Clash: everyone against everyone", k: "hero clash free for all ffa six 6 camera zoom lives respawn facing right stick panel",
    b: `<p><b>Hero Clash</b> is a free-for-all: up to six heroes on one stage, everyone fighting everyone. Pick <b>Players: Hero Clash</b> in the Versus Settings.</p>
<ul>
<li><b>The camera</b> zooms out to keep every hero in view and pans across wide stages, so you see much more of the stage than in a normal match.</li>
<li><b>The bottom panel</b> has a card for each hero with their health, hyper meter and portrait.</li>
<li><b>Turning around</b>: your hero can face the nearest opponent by itself, turn only when you flick the right stick, or both. Choose this in the editor under <b>Game settings</b> &gt; <b>How players' heroes turn around</b>.</li>
<li><b>Platforms</b>: some custom stages have ledges you can stand on (see the stage selector article).</li>
</ul>
<h4>Lives</h4>
<p>The <b>Lives</b> row (1 to 5) appears in the Versus Settings when Players is Hero Clash.</p>
<ul>
<li>Each card in the bottom panel shows diamonds: lit ones are lives left, dark ones are lives used.</li>
<li>A knocked-out hero with lives left comes back after 5 seconds; the card counts down 5, 4, 3...</li>
<li>The game ends when only one player has anything left, or at time over. At time over, the most lives plus health left wins.</li>
</ul>
<p>With <b>1 Life</b>, a K.O. puts the hero out for the rest of the game.</p>` },

  { s: "Playing the Party Edition", t: "Jin's Blodia hypers: hold down for the edge of the screen", k: "jin blodia punch vulcan fist missiles guns robot hyper combo hold down edge screen near hero clash team brawl",
    b: `<p>In Hero Clash and in Arcade's Team Brawl, Jin's two hypers with his robot, Blodia, come in two versions: the <b>giant fist</b> and the <b>missiles</b>. You choose while the hyper starts.</p>
<ul>
<li><b>Normal</b>: do the hyper as usual. The robot comes out near Jin.</li>
<li><b>Hold down</b>: do the hyper, then hold <b>down</b>. The robot comes in from the edge of the screen, wherever Jin is.</li>
</ul>
<p>You have about <b>0.6 seconds</b> from the hyper flash. Be holding down when the robot appears; letting go a moment early still counts. The down in the hyper's own motion doesn't set it off.</p>
<h4>The two missile versions</h4>
<ul>
<li><b>Normal</b> covers about one regular screen's width around Jin, with the shells packed closely together. Good against someone close.</li>
<li><b>Holding down</b> covers most of a wide screen, starting at the robot's side, with the shells spread out. Good for reaching someone far away or several heroes at once.</li>
</ul>
<p>Both versions follow the height of the floor Jin stands on. CPU players always use the normal version. In every other mode the hypers work as in the original game, and holding down does nothing.</p>` },

  { s: "Playing the Party Edition", t: "Team Play", k: "team play teams 2v2 3v3 arrows colours colors teammates friendly fire",
    b: `<p><b>Team Play</b> puts two teams on screen at once. Every player controls their own hero, and there is no tagging.</p>
<ol>
<li>In the Versus Settings pick <b>Players</b>: <b>2 vs 2</b>, <b>3 vs 3</b>, <b>1 vs 2</b>, <b>1 vs 3</b> or <b>2 vs 3</b>.</li>
<li>Set <b>Match</b> to <b>Team Play</b>.</li>
<li>On the Controllers screen, empty seats become CPU fighters.</li>
</ol>
<h4>The rules</h4>
<ul>
<li>You can't hurt your teammates.</li>
<li>Each player has one life. The match ends when a whole team is knocked out, or at time over.</li>
<li>The bottom panel shows team 1 on the left (1P, 3P, 5P) and team 2 on the right, each in its team's colour.</li>
<li>A coloured arrow with the player number floats over every fighter, so you can find your teammates in the crowd.</li>
</ul>
<h4>Changing the look</h4>
<p>In the editor, <b>Game settings</b>:</p>
<ul>
<li><b>Team Play arrows</b> turns the arrows over the fighters on or off.</li>
<li><b>Team Play colours</b> picks a colour for team 1 and team 2. The arrows and character panels change at once, even in a match in progress. <b>Default</b> goes back to 1P's colour for team 1 and 2P's colour for team 2.</li>
</ul>` },

  { s: "Playing the Party Edition", t: "Boss Clash: one boss against up to five", k: "boss clash boss screen health weaker stronger damage meter blocking block presets fewer challengers glass shatter super armor shield hyper combo break throw size giant big glass sweep knock down challengers cpu boss five against one crown",
b: `<p>One boss with super armor fights up to five heroes on one team. In the Versus Settings pick <b>Players: Boss Clash</b>, next to Hero Clash. Everybody has one life, and the challengers can't hurt each other.</p>
<p>On the Controllers screen the big seat on the right is the boss. Whoever takes it is the boss; if it stays empty, the computer is. The computer also plays every empty seat on the left. For fewer challengers, press <kbd>LB</kbd> / <kbd>RB</kbd> there: 1 to 5.</p>
<ul>
<li><b>Armor up:</b> hits, sweeps and launchers don't stagger or knock down the boss and only do a little damage. Throws don't work. Webs, ice and other holds don't catch the boss either. The boss glints while the armor is up; a skin can have its own armor colour (see "Saving and managing skins").</li>
<li><b>Breaking it:</b> land a hyper combo. The boss screen (below) can ask for more of them, or let damage break it. The armor bursts off the boss like glass, and for ten seconds (you can change that too) the boss staggers, can be knocked down, can be thrown and takes twice as much damage. Then the armor comes back.</li>
<li><b>The shield</b> on the boss's card shows it: whole, or broken and filling up again.</li>
<li><b>Without the shine:</b> to keep the boss's sprite clean, for example for recording clips, untick <b>Boss Clash super armor effect</b> in the editor's Game settings (Party extras). The armor itself works the same.</li>
</ul>
<h4>The boss screen</h4>
<p>Once everybody has picked, the boss screen opens, before the stage selector. It shows the boss at its size next to a challenger. The settings are kept for next time.</p>
<ul>
<li><b>Size</b>: <b>Normal</b>, <b>1.25x</b>, <b>1.5x</b>, <b>1.75x</b>, <b>2x</b> or <b>3x</b>. 2x works best for tall characters and 3x for small ones, like Servbot. Projectiles, beams, effects and hit boxes grow too, so a giant boss reaches further but is also easier to hit.</li>
<li><b>Health</b>: how much health the boss has compared with one challenger, <b>Normal</b> (the same), <b>1.5x</b>, <b>3x</b>, <b>4.5x</b>, <b>6x</b> or <b>9x</b>. It starts on 3x. Turn it down for fewer challengers, up for a long fight.</li>
<li><b>Damage</b>: how hard the boss hits, <b>Normal</b> to <b>3x</b>. It starts on 1.5x.</li>
<li><b>Meter gain</b>: how fast the boss fills its hyper meter, <b>Normal</b> to <b>5x</b>. It starts on 2x.</li>
<li><b>Blocking</b>: <b>Never</b> (the start value), <b>When broken</b> (only while the armor is off) or <b>Always</b>. A blocked hyper combo still counts against the armor.</li>
<li><b>Armor breaks by</b>: <b>Hypers</b> (the start value) or <b>Damage</b>, where every hit wears the armor down.</li>
<li><b>Hypers to break it</b>: how many hyper combos it takes to break the armor, <b>1</b> (the start value) to <b>5</b>. A hyper counts once, however many times it hits. The number on the shield is how many are left.</li>
<li><b>Damage to break it</b> (with Damage): the armor breaks once the boss has lost <b>5%</b>, <b>10%</b> (the start value), <b>15%</b> or <b>20%</b> of its health. The shield on its card runs empty as you hit it.</li>
<li><b>Armor returns</b>: how long the armor stays broken, <b>3</b>, <b>5</b>, <b>7</b>, <b>10</b> (the start value) or <b>15</b> seconds.</li>
<li><b>Preset</b>: a saved boss with its skin and all of these settings.</li>
</ul>
<p>Press <kbd>A</kbd> on the green row to go on to the stage. <kbd>B</kbd> on the stage selector brings you back.</p>
<h4>Presets</h4>
<ul>
<li>On the boss screen, <kbd>X</kbd> saves the boss as a preset (character, skin and settings) and <kbd>Y</kbd> saves the challengers.</li>
<li>At character select, <kbd>LB</kbd> opens the presets. The boss player sees the boss presets; the challengers see only the presets for as many challengers as you play with.</li>
</ul>
<p>A crown with <b>BOSS</b> marks the boss on the character select and in the fight. When the time runs out, the side with the bigger share of its health left wins.</p>` },
{ s: "Playing the Party Edition", t: "Tournaments: Knockout and Round Robin", k: "tournament knockout bracket losers bracket semifinal final champion round robin standings points tie six players cpu slots seats countdown one at a time simultaneous teams new each round",
    b: `<p>Six fighters, one champion. In the Versus Settings pick <b>Players: Tournament</b>, next to Hero Clash. Then choose:</p>
<ul>
<li><b>Format</b>: <b>Knockout</b> (lose and you're out) or <b>Round Robin</b> (everyone fights everyone once).</li>
<li><b>Matches</b>: <b>Simultaneous</b> (up to three fights at the same time) or <b>One at a Time</b> (one fight on the whole screen while the others watch).</li>
<li><b>Heroes per Player</b>: 1, 2 or 3. The bracket and the standings show everyone's whole team.</li>
</ul>
<h4>Knockout</h4>
<ul>
<li><b>Round 1</b>: three fights.</li>
<li><b>Semifinal</b>: the two winners with the least health left fight each other. The winner with the most health waits.</li>
<li><b>Final</b>: the winner of the semifinal against the one who waited.</li>
</ul>
<p>Everyone keeps their heroes for the whole tournament.</p>
<p>Set <b>Losers Bracket</b> to <b>On</b> and the three players who lost in round 1 play on, alongside the semifinal and the final. The two who lost most clearly fight first and the one who lost most closely waits. It decides the winner of the losers bracket; they don't fight the champion.</p>
<h4>Round Robin</h4>
<p>Five rounds of three fights, so everyone meets everyone once. A win is worth 1 point and the most points wins. If players are tied, the fight between them decides, then the health they had left over all their fights.</p>
<p><b>Teams</b> sets whether you pick once (<b>Same All Tournament</b>) or pick a new team before every round (<b>New Each Round</b>).</p>
<h4>Between the fights</h4>
<p>The bracket or the standings show what changed, then count down 30 seconds to the next fight. Press <b>Start</b> once the countdown runs to begin right away. <b>Change Character</b> in the pause menu starts the tournament again from round 1.</p>
<h4>Who sits where</h4>
<p>On the Controllers screen each row is a match: 1P against 2P, 3P against 4P, 5P against 6P. In a tournament you can take any slot, also with empty ones in between. The computer plays every empty slot. Other modes keep their own seats.</p>` },

  { s: "Playing the Party Edition", t: "Simultaneous matches and two monitors", k: "simultaneous split screen two 2 monitors second screen single hero duo full team final match cells",
    b: `<p>In a <b>Simultaneous</b> game every pair of players fights its own match, all at the same time. Pick <b>Match: Simultaneous</b> in the Versus Settings. <b>Heroes per Player</b> sets how many heroes each player picks for their match.</p>
<h4>One screen or two</h4>
<ul>
<li><b>Screens: 1 Monitor</b>: the matches share your screen in split screen.</li>
<li><b>Screens: 2 Monitors</b>: match 1 plays on the game's screen, the other matches on your second monitor. Handy when the players sit in two groups.</li>
</ul>
<h4>How it ends</h4>
<p>When a match ends, its winner is shown on that match's view. With one hero each, the winners go on to a final match. With more heroes each, the game ends once every match is over, and the team that won more of them wins.</p>
<h4>Settings in the editor</h4>
<p>Under <b>Game settings</b> &gt; <b>Simultaneous</b>:</p>
<ul>
<li><b>Remove finished matches from the screen</b>: a finished match's view goes away and the matches still running get its room. Off: every view stays until the whole game is over.</li>
<li><b>Countdown before it goes</b>: the finished match's results card counts down 0 to 10 seconds first, so everyone sees the change coming.</li>
<li><b>Move the views smoothly</b>: the finished view shrinks away and the others grow into its room, instead of jumping.</li>
</ul>
<p>The game runs at 60 frames a second; for the smoothest picture on both screens, use 60 Hz or 120 Hz screens.</p>` },

  { s: "Playing the Party Edition", t: "Character select: presets, skins and random colours", k: "character select skins colours colors random colours named palettes presets lb y rb random box question mark assist",
    b: `<p>At character select every player moves their own cursor. A few extras:</p>
<ul>
<li><b>The "?" box</b> in the top-left corner of the grid picks a random character. You still choose the assist type and skin yourself.</li>
<li><b>The same character</b> can be picked more than once on a team.</li>
</ul>
<h4>Skins</h4>
<p>After picking a character you choose its colours. The list starts with <b>RANDOM</b>, then the game's six colours, then <b>RANDOM COLOURS</b>, then your own skins (made in the editor's <b>Sprite editor</b>), then the <b>named palettes</b> if you installed them. Two special rows:</p>
<ul>
<li><b>RANDOM</b> picks one of the colours for you.</li>
<li><b>RANDOM COLOURS</b> (right after the six colours) gives the character brand-new random colours. Effects, skin tones and outlines stay as they are. Every time you move onto the row you get new ones: move off and back for another try, then lock the one you like. Turn the row off in <b>Game settings</b> &gt; <b>Party extras</b> &gt; <b>RANDOM COLOURS skin</b>.</li>
</ul>
<h4>Presets</h4>
<p>Presets are saved teams: characters, skins and assist types in one go.</p>
<ul>
<li>The team's lead player presses <kbd>LB</kbd> to open the presets panel and load one.</li>
<li>Once a team has locked its characters, assist types and skins, press <kbd>Y</kbd> before the VERSUS screen to save that team as a new preset.</li>
<li>In Hero Clash the panel has tabs (one hero, a team, a whole six-hero line-up) that you switch with <kbd>LB</kbd> / <kbd>RB</kbd>. Once every fighter is locked, <kbd>RB</kbd> before the VERSUS screen saves the whole line-up.</li>
</ul>
<p>See the <b>Presets</b> section to manage them in the editor.</p>` },

  { s: "Playing the Party Edition", t: "Stage and music selectors", k: "stage select selector tabs own tabs order favorites favourites star x custom test danger room mvc2 lb rb platforms y music select random floor break",
    b: `<p>After character select one player picks the stage, then the music.</p>
<h4>Stage selector tabs</h4>
<p>Press <kbd>LB</kbd> / <kbd>RB</kbd> to move between tabs:</p>
<ul>
<li><b>★ FAVORITES</b> (first): the stages you starred. Press <kbd>X</kbd> on any stage, in any tab, to star it, and <kbd>X</kbd> again to take the star off. Starred stages show a gold star on their picture. Favorites are saved for next time, and pressing <kbd>X</kbd> here never saves a preset.</li>
<li><b>MVC2</b>: the game's 17 stages, rebuilt as custom stages (and any custom stage you put there).</li>
<li>Then the other tabs, in the order set in the editor: a tab for each of the collection's other games whose stages you installed (for example <b>X-MEN</b> or <b>MSH</b>), any tab you made yourself, and <b>TEST</b> (the example stages).</li>
<li><b>CUSTOM</b> (second to last): the mod's own stages and the ones you build.</li>
<li><b>DANGER ROOM</b> (always last): the Danger Room Simulator, a stage that turns into another stage every so often. Picking it opens its <b>STAGES</b> and <b>MUSIC</b> pages instead of the music list; MUSIC has <b>NEXT SONG</b>: when the song ends, or when the stage changes. The <b>PRESET</b> row picks a ready-made set-up for this match (made in the editor, see "Danger Room presets").</li>
</ul>
<p>FAVORITES and CUSTOM always show; any other tab only shows when at least one stage is in it, so a stage pack you import brings its own tab. With many tabs the row scrolls to keep the open one in view (".." marks more tabs). See "Where a stage shows: Tabs and Plays in" in Stage editor basics to add, rename or reorder them.</p>
<p>The selector only shows stages offered in the mode you're playing (a stage can be set to Hero Clash only or regular matches only), and <b>RANDOM</b> only picks from those.</p>
<h4>Platforms</h4>
<p>Some custom stages have platforms: ledges you jump up through from below and land on, double tap down on to drop through, or walk off to fall. They only work in Hero Clash. In Hero Clash, <kbd>Y</kbd> on the stage selector switches them on or off for the match (<b>PLATFORMS ON / OFF</b> in the footer). A few stages need their platforms and keep them: the footer says <b>ALWAYS ON</b> there. Not on the DANGER ROOM tab: the Danger Room's STAGES page has its own <b>PLATFORMS</b> row (on, off or random per stage).</p>
<h4>Breaking floors</h4>
<p>On some stages the floor cracks after hard landings and finally breaks, dropping every fighter to the floor below. This happens in every kind of match, not only Hero Clash.</p>
<h4>Music</h4>
<p>Next comes <b>SELECT MUSIC</b>: <b>STAGE DEFAULT</b>, the random choices, or any single song. <kbd>LB</kbd> / <kbd>RB</kbd> switch between the games' songs. See the <b>Music</b> section.</p>` },

  { s: "Playing the Party Edition", t: "Your own buttons and the results screen", k: "buttons controls preset scheme remap button layout one-button special hyper easy simple pause start select back view controllers results wins tally winner crown rematch",
    b: `<h4>Your own buttons</h4>
<p>Every player can set up their own buttons. The layout stays with <b>their controller</b>, whatever seat it's on next time.</p>
<ul>
<li><b>Players 3 to 6</b>: press <b>Start</b> during a fight. The game pauses and your <b>Buttons</b> page opens. While the pause menu is open, <b>Select</b> (Back / View) opens it too.</li>
<li><b>Anyone</b>: on the <b>Controllers</b> screen, press <b>Select</b> on your controller (<b>Select</b> + <b>Start</b> still leaves).</li>
</ul>
<p>On the Buttons page:</p>
<ol>
<li><b>Up</b> / <b>Down</b> picks a button.</li>
<li><b>Left</b> / <b>Right</b> changes what it does: LP, LK, HP, HK, A1, A2, <b>Special</b>, <b>Hyper</b> or a combination.</li>
<li><b>Start</b> saves, <b>B</b> cancels, <b>Y</b> drops this controller's own buttons, so it follows the game's own Controller Settings again.</li>
</ol>
<h4>Buttons in the editor</h4>
<p><b>Controls</b> (left menu) shows all six players side by side. Pick what each button does; every change is saved at once and works right away, even in a fight.</p>
<ul>
<li>Press a button on a controller and it lights up at its player, so you can see who is who.</li>
<li><b>Apply a preset</b> gives that player a ready set of buttons. <b>One-button moves</b> is built in: LB does specials, LT does hypers, RB and RT call assists.</li>
<li><b>Save as preset…</b> keeps a player's buttons under a name, so you can give them to any player later.</li>
<li><b>All six players</b> (at the top) saves everybody's buttons as one preset, and applies one to the whole group at once. <b>Your button presets</b> at the bottom is where you rename or delete them.</li>
<li><b>Copy to all</b> gives all six players the same buttons. <b>Use the game's settings</b> undoes a player's buttons.</li>
<li>These belong to the player's seat, whatever controller sits there. If that player saves other buttons in the game later, the newer ones are used.</li>
</ul>
<h4>One-button specials and hypers</h4>
<p>Set a button to <b>Special</b> or <b>Hyper</b> and it does the whole move for you. It works for all six players in every match type.</p>
<ul>
<li>Hold a direction while you press it to pick another move: forward, back, down, up, or no direction. Forward means toward where your hero is facing.</li>
<li>The moves are the same ones the collection uses for its own one-button controls. A hyper still needs meter.</li>
<li>Charge moves take about a second, because the button holds the charge for you. Keep it held to mash moves like Chun-Li's kicks.</li>
<li>You can set them on the Buttons page, on the editor's <b>Controls</b> page, or in the game's own <b>Controller Settings</b> (Special Move and Hyper Combo).</li>
</ul>
<h4>Results screen: who's winning</h4>
<p>After every Versus game the results window shows a card for each player, and each CPU fighter, with their wins so far.</p>
<ul>
<li>This game's winner gets a gold frame, a crown and <b>WINNER</b>.</li>
<li>Whoever leads overall has a gold number.</li>
<li>Rematches keep counting. Starting a new game from the Versus Settings starts a new count.</li>
</ul>` },

  // ------------------------------------------------------------------ Game settings
  { s: "Game settings", t: "The Game settings page", k: "game settings overview global stage editor own settings saved at once party.ini sections graphics simultaneous hero clash",
    b: `<p><b>Game settings</b> (left menu) holds the settings for the whole Party Edition, not for one character. Changes are saved the moment you make them, and apply right away, even to a game in progress. In the offline editor they are saved too and the game uses them at its next start.</p>
<p>Every stage uses these unless it sets its own in the <b>Stage editor</b> (Lighting &amp; effects tab: <b>Light on fighters</b>, <b>Atmosphere</b> and the others marked "Game setting"). They are in groups:</p>
<ul>
<li><b>Shadows</b>, <b>Stage effects</b>, <b>Light on the fighters</b> and <b>Hyper combos</b>: how the fights look.</li><li><b>Party extras</b>: the song banner, the select sphere, the Boss Clash super armor effect, Team Play arrows and colours, the RANDOM COLOURS skin.</li>
<li><b>Simultaneous</b>: what happens to a finished match's view (see the Simultaneous article in "Playing the Party Edition").</li>
<li><b>Hero Clash</b>: <b>How players' heroes turn around</b>.</li>
<li><b>Keys</b>: <b>Original look on / off</b>, the key that switches the visual extras off and on in a fight.</li>
</ul>
<p>Some rows grey out when they don't apply, for example <b>Rim glow style</b> when <b>Fighter lighting</b> is set to normal maps only, or the countdown when finished matches aren't removed.</p>
<p>If you aren't sure about a setting, try it: everything can be changed back, and a match in progress shows the change at once.</p>` },

  { s: "Game settings", t: "Shadows, lighting and atmosphere", k: "character shadows sprite shadows flat original round moving stages sun special move light effect shadows stage light fighter shaders fighter lighting rim glow normal maps smoothing light strength atmosphere smoke embers",
    b: `<h4>Shadows</h4>
<ul>
<li><b>Character shadows</b>: <b>Sprite shadows on the stage</b> (each fighter casts a shadow in its own shape that falls onto the floor, steps and props in 3D), <b>Flat sprite shadows</b> (a slanted shadow behind the fighter) or <b>Original round shadows</b> (the game's own).</li>
<li><b>Shadows on moving stages</b>: stages whose scenery turns (turning 3D models, as on River Raft and Glacier). <b>Sun turns with the stage</b> lets the shadows swing round; <b>Turns, kept behind fighters</b> never lets them fall in front; <b>Off (fixed light)</b> keeps a fixed light. Only with sprite shadows on the stage.</li>
<li><b>Effect shadows</b>: fighters near a bright special move cast a second, lighter shadow away from it. 0% turns them off.</li>
</ul>
<h4>Light on the fighters</h4>
<ul>
<li><b>Fighter shaders</b>: the mod draws the fighters itself so stage light can shade them. Off: the game's own drawing. The settings below need it on.</li>
<li><b>Stage light on fighters</b>: each stage's lights shine on the fighters (set in the Stage editor).</li>
<li><b>Fighter lighting</b>: <b>Rim glow</b> (edges facing a light glow in its colour), <b>Normal maps</b> (fighters shaded like rounded 3D shapes) or <b>Normal maps + rim glow</b> (the default).</li>
<li><b>Rim glow style</b>: <b>Bold</b> or the thinner <b>Classic</b>.</li>
<li><b>Normal-map smoothing</b>: low = crisp bumps for every painted fold, high = softer shapes.</li>
<li><b>Light strength</b>: how strongly each stage's lights (and the lava's glow) shine on the fighters. 100% is the default.</li>
</ul>
<h4>Stage effects</h4>
<ul>
<li><b>Special move light</b>: fireballs, beams and hit sparks light up the stage and nearby fighters in their own colour. 0% turns it off.</li>
<li><b>Stage atmosphere</b>: the moving effects of each stage's effects kit (rain, snow, petals, lava smoke and embers, cave mist and drips). Off: none on any stage.</li>
<li><b>Atmosphere strength</b>: how thick and bright it is.</li>
<li><b>Smoke and embers</b> (lava effects kit): <b>Follow the stage</b> (they stay in place as the camera moves) or <b>Fixed to the screen</b>.</li>
</ul>
<p>If your PC struggles, turning off <b>Fighter shaders</b> or <b>Stage atmosphere</b> is the quickest way to make the game lighter.</p>` },

  { s: "Game settings", t: "Hyper combos, Hero Clash and party settings", k: "hyper combo background player colour blue no effect light beams far glow flash streaks spin flash facing turn around team play arrows colours random colours boss clash super armor shader shine glass effect off",
    b: `<h4>Hyper combos</h4>
<ul>
<li><b>Hyper combo background</b>: the screen behind a hyper combo. <b>Party Edition (player colour)</b> tints it in the colour of the player who did the hyper; <b>Game default (blue)</b> is the original; <b>No effect</b> keeps the stage as it is. Skins can choose their own in the Sprite editor (<b>Hyper background</b>).</li>
<li><b>One-player hyper background</b>: used instead when only one person is playing a regular match, Arcade or Training. It starts at <b>Game default (blue)</b>.</li>
<li><b>Hero Clash hyper background</b>: the same, for Hero Clash only. It starts at <b>No effect</b>, so the stages' own hyper combo effects show.</li>
<li><b>Team Play hyper background</b>: the same, for Team Play and for Team Brawl in Arcade. It starts at <b>No effect</b> too.</li>
<li><b>Hyper combo effects</b>, <b>Hero Clash hyper combo effects</b> and <b>Team Play hyper combo effects</b>: a tick box for each piece of the effect. <b>Light beams</b> (the purple and white rays), <b>Far glow</b> (the glowing ball flying away in the distance), <b>Flash streaks</b> (white streaks at the hero) and <b>Spin flash</b>. Untick a piece to hide it.</li>
</ul>
<h4>Hero Clash</h4>
<ul>
<li><b>How players' heroes turn around</b>: <b>Automatic</b> (face the nearest opponent), <b>Right stick</b> (turn only when the player flicks the right stick left or right) or <b>Both</b> (automatic, and a flick turns the hero for a moment to correct it).</li>
</ul>
<h4>Party extras</h4>
<ul>
<li><b>Boss Clash super armor effect</b>: the shine on the boss while its super armor is up, and the glass that bursts off when it breaks. Untick it for a clean sprite, for example when recording clips; the crystal on the boss's card still shows the armor.</li>
<li><b>Team Play arrows</b>: the numbered arrows over the fighters in Team Play.</li>
<li><b>Team Play colours</b>: a colour picker for <b>Team 1</b> and <b>Team 2</b>, each with a <b>Default</b> button.</li>
<li><b>RANDOM COLOURS skin</b>: the row right after the six built-in colours in every character's skin list. Untick to take it away.</li>
<li><b>Song banner</b>: a "NOW PLAYING" panel with the song's name slides in when a fight's song starts (and each time the Danger Room changes song).</li>
<li><b>Party select sphere</b>: the character select sphere shifts through the rainbow with disco lights behind it. Off: the game's own blue sphere.</li>
</ul>
<h4>Keys</h4>
<ul>
<li><b>Original look on / off</b>: the key (Insert by default) that switches the Party Edition's visual extras off in a fight and back on: fighter lighting, stage atmosphere, special-move light, projected shadows, reflections. Stages, camera and gameplay stay. Click the button and press the new key; <b>Default</b> goes back to Insert, <b>None</b> turns the key off. It isn't saved: a restart brings the extras back.</li>
</ul>` },

  // ------------------------------------------------------------------ Presets
  { s: "Presets", t: "What presets are", k: "presets overview saved teams load lb save y rb character select party_presets",
    b: `<p>A <b>preset</b> is a saved team: the characters, their skins and their assist types. At character select, instead of picking everything one by one, the team's lead player presses <kbd>LB</kbd> and loads a preset in one go. Great for a group that always plays its favourite teams.</p>
<p>Presets are kept in separate lists by team size:</p>
<ul>
<li><b>1 vs 1 · Single Hero</b>: one character (also used for Simultaneous with one hero each).</li>
<li><b>2 vs 2 · 2 Heroes</b>: two characters.</li>
<li><b>3 vs 3 · Full Team</b>: three characters.</li>
<li><b>Hero Clash · 6 Heroes</b>: a whole Hero Clash line-up, 1P to 6P.</li>
<li><b>Boss Clash · Boss</b>: a boss with its skin, size, health, damage, meter gain, blocking and the hypers it takes to break its armor.</li>
<li><b>Boss Clash · Challengers</b>: a separate list each for 1, 2, 3, 4 and 5 challengers.</li>
</ul>
<h4>Two ways to make one</h4>
<ul>
<li><b>In the game</b>: once a team has locked its characters, assist types and skins, press <kbd>Y</kbd> before the VERSUS screen. In a six-fighter Hero Clash, once every fighter is locked, press <kbd>RB</kbd> before the VERSUS screen to save the whole line-up. In Boss Clash, press <kbd>X</kbd> (the boss) or <kbd>Y</kbd> (the challengers) on the boss screen.</li>
<li><b>In the editor</b>: on the <b>Presets</b> page (next article).</li>
</ul>
<p>Both end up in the same lists, saved in <code>party_presets.json</code> in the game folder. The editor shows teams you saved in the game too: it reloads the list whenever you come back to its window.</p>` },

  { s: "Presets", t: "Making and editing presets in the editor", k: "presets page new preset edit name character skin assist type alpha beta gamma move up down delete order",
    b: `<p>Open <b>Presets</b> in the left menu.</p>
<ol>
<li>Pick the list at the top: <b>1 vs 1 · Single Hero</b>, <b>2 vs 2 · 2 Heroes</b>, <b>3 vs 3 · Full Team</b>, <b>Hero Clash · 6 Heroes</b>, <b>Boss Clash · Boss</b> or <b>Boss Clash · Challengers</b> (then choose how many).</li>
<li>Press <b>+ New preset</b>. A new card appears with some starting characters, its name ready to type.</li>
<li>Type a name for the preset.</li>
<li>For each slot, choose the <b>Character</b>, the <b>Skin</b> and, in team presets, the <b>Assist type</b> (α alpha, β beta or γ gamma). The slots are named <b>Point (1st)</b>, <b>2nd</b> and <b>3rd</b> in a team, and <b>1P</b> to <b>6P</b> in a Hero Clash line-up.</li>
</ol>
<p>Everything is saved as you go. The game uses it from the next character select.</p>
<h4>Skins in a preset</h4>
<p>The <b>Skin</b> list has the game's six colours (<b>LP color</b> to <b>A2 color</b>), then your own skins for that character, then the named palettes. The winner portrait on the card shows the skin's own winner art if it has one. If a skin has been deleted or renamed since, it shows as "(missing)".</p>
<h4>Tidying up</h4>
<ul>
<li><b>↑</b> / <b>↓</b> move a preset up or down. The game's presets panel lists them in this order, so put your favourites first.</li>
<li><b>Delete</b> removes a preset (it asks first).</li>
</ul>
<p>A boss preset also has <b>Boss size</b>, <b>Health</b>, <b>Damage</b>, <b>Meter gain</b>, <b>Blocking</b> and what breaks the armor, the same settings as the boss screen in the game.</p>
<p>Hero Clash line-ups and Boss Clash presets have no assist types: everyone fights on their own.</p>` },

  // ------------------------------------------------------------------ Music
  { s: "Music", t: "Music in the Party Edition", k: "music overview songs tracks select music stage default random custom mvc2 page",
    b: `<p>In the Party Edition the music is chosen after the stage. The <b>SELECT MUSIC</b> list offers:</p>
<ul>
<li><b>STAGE DEFAULT</b>: the stage's own song. For a custom stage, that is the song chosen for it in the Stage editor.</li>
<li><b>RANDOM (ALL)</b>, <b>RANDOM (MVC2)</b> and, once you have added songs, <b>RANDOM (CUSTOM)</b>. Each of the other games' tabs has its own random row too.</li>
<li>Any single song.</li>
</ul>
<p><kbd>LB</kbd> / <kbd>RB</kbd> switch between the games: MvC2, the collection's other games, and your own songs.</p>
<h4>The Music page</h4>
<p>Open <b>Music</b> in the left menu. It has three lists:</p>
<ul>
<li><b>Your songs</b>: the songs you added, with their name, volume and size.</li>
<li><b>MvC2 tracks</b>: the game's own songs, each with the stages it plays on ("Plays on: ...").</li>
<li><b>Songs from the other games</b>: the 170 songs of the collection's other games, loaded only when you ask for them.</li>
</ul>
<p>Press <b>▶</b> on any row to listen in the editor (press it again, now <b>■</b>, to stop). <b>⬇</b> downloads a song: your songs as .wav files, the game's tracks as .ogg files.</p>` },

  { s: "Music", t: "Adding your own songs", k: "add songs upload mp3 ogg wav flac m4a convert volume rename delete custom music party_music",
    b: `<ol>
<li>Open the <b>Music</b> page and press <b>+ Add songs</b>.</li>
<li>Pick one or more audio files. Anything your browser can play works: mp3, ogg, wav, flac, m4a and more.</li>
<li>Wait while the editor converts and sends them. The status line shows the progress for each file.</li>
</ol>
<p>The songs now appear under <b>Your songs</b>, and in the game's music selector under the custom tab. With at least one song, the game also offers <b>RANDOM (CUSTOM)</b>.</p>
<h4>Changing a song</h4>
<ul>
<li><b>Name</b>: click the name and type a new one. This is the name shown in the game (in capitals).</li>
<li><b>Volume</b>: 25% to 200%; 100% plays the file as it is. Use it to match a quiet or loud song to the game's own tracks. While the song plays in the editor you hear the change as you drag.</li>
<li><b>Delete</b>: removes the song from the mod. This can't be undone, so keep your original file.</li>
</ul>
<p>Changes are saved as you make them.</p>
<h4>Good to know</h4>
<ul>
<li>Songs are converted to the same format as the game's tracks (48 kHz stereo WAV) and stored in the <code>party_music</code> folder in the game folder. WAV files are large: the size of each song is shown next to it.</li>
<li>Songs loop in the game, so a song that flows from its end back into its start sounds best.</li>
</ul>` },

  { s: "Music", t: "Choosing the music for a stage", k: "stage music default custom stage music row built-on stage song listen stage default",
    b: `<p>Each stage has a default song, played when <b>STAGE DEFAULT</b> is picked on the music selector.</p>
<h4>MvC2 stages</h4>
<p>The game's own stages play their own songs. The <b>MvC2 tracks</b> list on the Music page shows which song goes with which stage.</p>
<h4>Your custom stages</h4>
<ol>
<li>Open the stage in the <b>Stage editor</b> and go to the <b>Stage</b> tab on the right.</li>
<li>In the <b>Music</b> row, pick a song. The list has <b>Built-on stage's music</b> (the song of the MvC2 stage it is built on), the <b>MvC2</b> songs, <b>Your songs (Music page)</b> and the songs of each of the collection's other games.</li>
<li>Press <b>▶</b> next to it to listen.</li>
<li><b>Save</b> the stage.</li>
</ol>
<p>That song now plays whenever someone picks the stage and leaves the music on <b>STAGE DEFAULT</b>. Players can still pick any other song or a random one on the music selector.</p>
<p>Tip: a stage rebuilt from one of the other games sounds right with a song from that game.</p>` },

  { s: "Music", t: "Songs from the other games in the collection", k: "other games x-men children of the atom marvel super heroes xvsf mshvsf marvel vs capcom punisher songs ogg download all load",
    b: `<p>The collection's other games (X-Men: Children of the Atom, Marvel Super Heroes, X-Men vs. Street Fighter, Marvel Super Heroes vs. Street Fighter, Marvel vs. Capcom and The Punisher) have 170 songs between them.</p>
<h4>In the game</h4>
<p>There is nothing to set up. On the music selector, <kbd>LB</kbd> / <kbd>RB</kbd> switch between the games' tabs (MvC2, X-Men, MSH, XvSF, MSHvSF, MvC, Punisher, Custom). Each tab has its own random row.</p>
<h4>In the editor</h4>
<p>On the <b>Music</b> page, under <b>Songs from the other games</b>:</p>
<ol>
<li>Press <b>Load songs from the other games</b>. A list appears for each game, with its number of songs and total size.</li>
<li>Open a game's list. Each song shows its length.</li>
<li>Press <b>▶</b> to listen, <b>⬇</b> to save a song as an Ogg file, or <b>⬇ All</b> on a game to save all its songs (one file each).</li>
</ol>
<p>The editor remembers that you loaded them and shows them again on later visits. <b>Hide these songs</b> takes the lists away again.</p>
<p>These songs can also be a custom stage's default music: pick them in the Stage editor's <b>Music</b> row.</p>` },
]);
