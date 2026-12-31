GUIDE_PARTS.push(...[
  { s: "Characters", t: "The Characters pages: an overview", k: "characters sprite editor moves sounds art overview start menu pages fighter",
    b: `<p>Everything about the fighters lives under <b>Characters</b> in the menu on the left. It has four pages:</p>
<ul>
<li><b>Sprite editor</b>: the character's colours (palettes), your skins, effect colours, pixel edits, redrawn frames and sprite sheets.</li>
<li><b>Moves</b>: every move by name, played with its hit / hurt boxes and frame data. You can also change the boxes.</li>
<li><b>Sounds</b>: the character's voice clips and sound effects. Listen to them, or give a skin its own sounds.</li>
<li><b>Character art</b>: the VERSUS hexagon, the winner portrait, the character select portrait, the life-bar icon and the name plate. Give a skin its own art.</li>
</ul>
<p>All four pages share the <b>character list</b> on the left. Click a name to open that character. Type in <b>Filter characters</b> to find one fast. The small code next to each name is the game's own number for the character.</p>
<p>They also share the <b>Skins</b> box on the right. A skin is your own version of a character: its colours, plus any pixel edits and redrawn frames. Sounds and art you add belong to the skin that is loaded in that box, so load (or save) a skin first when you want to change them.</p>
<p>Everything you save shows up in the game. Skins appear in each character's skin list on the select screen. Box changes and effect colours are used from the next match.</p>`
  },
  { s: "Characters", t: "Simple and Advanced mode", k: "simple advanced mode switch toggle beginner hide pixel tools easy recolour only",
    b: `<p>At the top of the sprite view is a switch with two sides: <b>🎨 Simple</b> and <b>✏️ Advanced</b>. It decides how much of the Sprite editor you see. The editor remembers your choice, and it starts in Simple.</p>
<h4>Simple</h4>
<p>For recolouring and looking. You get everything you need to make a colour skin:</p>
<ul><li>The palette, effect colours, labels, named palettes and your skins on the right.</li>
<li>Playing animations: <b>Play</b>, the frame arrows, zoom, <b>Fit</b>, <b>Face right</b> and a plain background.</li>
<li>The <b>Moves</b>, <b>Animations</b> and <b>All frames</b> lists, hit / hurt boxes and throw boxes.</li>
</ul>
<p>The pixel tools are hidden, so you can't change a drawing by accident.</p>
<h4>Advanced</h4>
<p>Everything in Simple, plus the tools that change the drawings themselves:</p>
<ul><li><b>Edit pixels</b> (pencil, eraser, select, pin to piece) and <b>Clear this frame</b>.</li>
<li><b>Redraw this frame</b>, for drawing a frame freely, and <b>Keep text direction</b>, so words on it never turn backwards.</li>
<li><b>⬇ Import sheet</b>, <b>Import image…</b> and dropping pictures onto the sprite.</li>
<li><b>Saved pixels</b> and <b>Sheets</b>.</li>
<li><b>Ghost frames</b> and <b>Show original</b>, for tracing, and the pixel grid.</li>
<li>The redraw progress tools under the frames: <b>✨ Auto-fill from this frame</b>, <b>✓ Done</b>, <b>Next unfinished</b> and <b>Hide done</b>.</li>
<li><b>⬆ Export</b>, to save frames as PNG pictures.</li></ul>
<h4>Good to know</h4>
<ul><li>Switching to Simple only hides tools. Your pixel edits and redrawn frames stay in your skins and still show in the game.</li>
<li>Switching to Simple while you are editing pixels places any floating selection and leaves pixel edit.</li>
<li>The switch only affects the Sprite editor. The Moves, Sounds and Character art pages look the same in both modes.</li></ul>` },
  { s: "Characters", t: "Finding your way around the Sprite editor", k: "sprite editor layout zoom play pause frames animations all frames face right background settings gear keyboard shortcuts",
    b: `<p>The <b>Sprite editor</b> shows the character in the middle, the colour panels on the right, and the animations underneath.</p>
<h4>Watching the character</h4>
<ul>
<li><b>Play</b> (<kbd>Space</kbd>) plays the animation; ◀ ▶ (or the arrow keys, or <kbd>,</kbd> <kbd>.</kbd>) step one frame.</li>
<li><b>Zoom</b>: the slider, or Ctrl + mouse wheel over the sprite. <b>Fit</b> (<kbd>0</kbd>) fits the sprite in view. Middle-drag (or Space + drag) pans.</li>
<li><b>Pixel grid</b>, <b>Face right</b> and <b>Plain background</b> (with a colour of your choice) change how the view looks.</li>
<li><b>Boxes</b> (<kbd>H</kbd>) shows the hit / hurt boxes; <b>Throw boxes</b> adds the throw ones.</li>
</ul>
<h4>Choosing what to look at</h4>
<p>Under the sprite are three tabs:</p>
<ul>
<li><b>Moves</b>: every animation by name (idle, walk, LP, LK...) with its frame data.</li>
<li><b>Animations</b>: every animation as a compact list.</li>
<li><b>All frames (incl. effects)</b>: every single drawing of the character, including fireballs, beams and other effects.</li>
</ul>
<p>The <b>Frames</b> strip shows the drawings of the current animation.</p>
<h4>Help and settings</h4>
<p>The ⌨ button in the sprite view lists every keyboard shortcut. The ⚙ button holds a few settings: whether to ask before turning on <b>Redraw this frame</b>, and whether the animations that use a clicked colour or frame should blink and be listed in a message.</p>`
  },
  { s: "Characters", t: "Palettes and colours explained", k: "palette colours colors rows swatches built-in LP LK HP HK A1 A2 start from adjust hue saturation lightness labels revert",
    b: `<p>Every character is drawn with <b>8 palettes</b> (the rows numbered 0 to 7 in the <b>Palette</b> box). Each row has 16 slots: the first one is always see-through, the other 15 are colours. Palette 0 is the fighter's main colours. Palettes 3 and 4 hold effect colours that every built-in colour set shares.</p>
<h4>The six built-in colours</h4>
<p>MvC2 gives every character six colour sets, one for each button you could pick with: <b>LP</b>, <b>LK</b>, <b>HP</b>, <b>HK</b>, <b>A1</b> and <b>A2</b>. The <b>Start from</b> buttons load one of them. A skin always remembers which set it started from.</p>
<h4>Changing colours</h4>
<ol>
<li>Click a swatch, or click the sprite to pick the colour under the mouse. Shift-click or Ctrl-click to select several.</li>
<li>Change them with the colour box next to the swatches, or move all selected colours at once with <b>Adjust selection</b>: <b>Hue</b>, <b>Saturation</b> and <b>Lightness</b>. <b>Reset</b> puts the sliders back.</li>
</ol>
<p>Selected colours blink on the sprite so you can see where they are (<b>Flash selected colors</b>, <kbd>F</kbd>). <b>Undo</b> / <b>Redo</b> work as usual (Ctrl+Z / Ctrl+Y). <b>Revert to built-in</b> goes back to the built-in colours you started from.</p>
<h4>Labels</h4>
<p>Groups of colours you keep coming back to (all the skin tones, the costume) can get a name. Select the colours, type a name in <b>Labels</b>, press <b>Save label</b>. Clicking the label later selects those colours again.</p>
<p>Tip: the game keeps colours with 16 shades per channel, so two colours that are very close may come out the same.</p>`
  },
  { s: "Characters", t: "How to: make your own colour skin", k: "how to make skin recolour recolor costume new colours save tutorial",
    b: `<p>A colour skin is the quickest way to make a character your own. No drawing needed.</p>
<ol>
<li>Open the <b>Sprite editor</b> and click the character in the list on the left.</li>
<li>Under <b>Palette</b>, pick a starting point with <b>Start from</b> (LP, LK, HP, HK, A1 or A2). You can also click a skin under <b>Named palettes</b>, or press <b>🎲 Random palette</b> for a surprise.</li>
<li>Click a colour on the sprite (or a swatch). Shift-click more colours that belong together, for example every shade of the costume.</li>
<li>Drag <b>Hue</b> to change the colour, then <b>Saturation</b> and <b>Lightness</b> to fine-tune. Keeping the shades together like this keeps the shading looking right. For one exact colour, use the colour box instead.</li>
<li>Press <b>Play</b> and look at a few moves (and the <b>All frames</b> tab) to check nothing looks odd.</li>
<li>Type a name in <b>Skin name</b> in the <b>Skins</b> box and press <b>Save</b>.</li>
</ol>
<p>That's it: the skin is now in the character's skin list on the game's select screen.</p>
<p>Tips:</p>
<ul>
<li>Turn on <b>Mark effect colours</b> > <b>Show on sprite</b> first if you're not sure which colours are the fighter and which are fireballs or sparks.</li>
<li>To change it later, click the skin in the <b>Skins</b> box, make your changes and <b>Save</b> again with the same name (it asks before replacing).</li>
</ul>`
  },
  { s: "Characters", t: "Saving and managing skins", k: "skins save delete load limit hyper background super armor color boss clash skin name party_palettes 100",
    b: `<p>A <b>skin</b> is a character's colours plus any pixel edits and redrawn frames you made. Skins are kept in the mod's <code>party_palettes</code> folder in the game folder.</p>
<h4>Saving</h4>
<ol>
<li>Type a name in <b>Skin name</b> (letters, numbers and spaces).</li>
<li>Press <b>Save</b>. If a skin with that name exists, the editor asks before replacing it.</li>
</ol>
<p>Each character can have <b>100</b> skins of your own. The count is shown next to <b>Skins</b>.</p>
<h4>Using the list</h4>
<ul>
<li>Click a skin to load it. The palette box then says "custom" and the skin's name.</li>
<li>A small badge on a skin shows how many pixels were edited and how many frames were redrawn.</li>
<li>⇩ saves the skin as a package to share (see "Sharing skins").</li>
<li>× deletes it (it asks first).</li>
</ul>
<h4>Hyper background</h4>
<p>Each skin can pick its own screen behind its hyper combos with <b>Hyper background</b>: <b>Game settings choice</b> (the default), <b>Player colour</b>, <b>This colour:</b> (pick one), <b>Game default (blue)</b> or <b>No effect</b>. It's saved with the skin.</p>
<h4>Super armor colour</h4>
<p>In <b>Boss Clash</b> the boss wears super armor. With <b>Super armor colour</b> a skin can have its own: pick <b>This colour:</b> and choose one. It colours the shine on the sprite and the shield on the boss's card. The default is blue. It's saved with the skin, so the built-in colours always wear the blue one.</p>
<h4>Steady colours</h4>
<p>Some fighters' colours shimmer or flash white in the game (Iceman, Silver Samurai...). Tick <b>Steady colours (no shimmer or white flashes)</b> to keep this skin's colours steady. It's saved with the skin.</p>
<h4>Good to know</h4>
<ul>
<li>Sounds and art you add on the <b>Sounds</b> and <b>Character art</b> pages belong to the skin that was loaded.</li>
<li>Changing hit / hurt boxes on the <b>Moves</b> page is not part of a skin: it changes the character for every skin.</li>
<li>Pixel edits aren't kept until you press <b>Save</b>.</li>
</ul>`
  },
  { s: "Characters", t: "Picking skins in the game", k: "skin list select screen in game colour choice random row named palettes how many choose lock",
    b: `<p>After you choose a character on the Party Edition select screen, a <b>skin list</b> opens above it. Each row has a strip of the skin's colours and its name.</p>
<h4>What's in the list, in order</h4>
<ol>
<li><b>RANDOM</b>: locks in any of the character's colours or skins at random.</li>
<li>The six built-in colours (LP, LK, HP, HK, A1, A2).</li>
<li><b>RANDOM COLOURS</b>: new random colours made on the spot (it can be turned off).</li>
<li>Your own skins (up to 100).</li>
<li>The <b>named palettes</b>, if they were installed.</li>
</ol>
<h4>Moving around</h4>
<ul>
<li><b>Up / Down</b>: one row (it wraps round).</li>
<li><b>Left / Right</b>: a page of rows.</li>
<li><b>Right stick</b>: scroll fast.</li>
<li>An attack button locks in the highlighted skin.</li>
</ul>
<p>Each player steers only their own list.</p>`
  },
  { s: "Characters", t: "Named palettes", k: "named palettes ready-made colour schemes installer option load copy",
    b: `<p><b>Named palettes</b> are ready-made colour schemes that come with the mod: about 30 for every character, each with its own name. They are an option in the installer (<b>Named palettes</b>). Installing them never overwrites a file you already have.</p>
<h4>In the game</h4>
<p>They are listed in the skin list after your own skins, so they're picked like any other skin.</p>
<h4>In the editor</h4>
<p>The <b>Named palettes</b> box (at the bottom of the right column of the Sprite editor) lists them for the open character. They can't be changed or deleted there, but you can use them as a starting point:</p>
<ol>
<li>Click one. Its colours load, and its name goes into <b>Skin name</b>.</li>
<li>Change whatever you like.</li>
<li>Press <b>Save</b> in the <b>Skins</b> box. It's now one of your own skins (it counts towards your 100), and the named palette stays as it was.</li>
</ol>
<p>If the box says "None installed for this character", run the installer again with <b>Named palettes</b> ticked.</p>`
  },
  { s: "Characters", t: "Random palettes and the RANDOM COLOURS skin", k: "random palette dice keep skin random fx palette RANDOM COLOURS reroll game settings",
    b: `<h4>In the editor</h4>
<p>Just above <b>Adjust selection</b> are two dice buttons:</p>
<ul>
<li><b>🎲 Random palette</b>: new random colours for the character's own colours (not the effect colours). Each colour family gets its own new hue, but the dark-to-light shading stays, so the sprite still reads.</li>
<li><b>🎲 Random FX palette</b>: the same, for the effect colours only (fireballs, beams, sparks).</li>
<li><b>keep skin</b> (on by default) leaves skin tones alone. Untick it if you want green or blue skin too.</li>
</ul>
<p>Press again for another one, Ctrl+Z to go back. When you like one, save it as a skin.</p>
<h4>In the game: RANDOM COLOURS</h4>
<p>Right after the six built-in colours in every character's skin list there's <b>RANDOM COLOURS</b>: the character in new random colours. Effects, skin tones and outlines stay as they are. Every time you move onto that row you get new ones, so move off and back for another try, then lock in the one you like.</p>
<p>Don't want the row? Turn off <b>RANDOM COLOURS skin</b> in <b>Game settings</b> &gt; <b>Party extras</b>.</p>
<p>Not to be mixed up with <b>RANDOM</b> at the top of the list, which picks one of the existing colours or skins.</p>`
  },
  { s: "Characters", t: "Effect colours: what glows in the game", k: "effect colours fx glow light shaded helpers mark show on sprite auto-detect back to default star",
    b: `<p>In the game, sprites drawn with <b>effect colours</b> glow and light up the stage: fireballs, beams, lightning, sparks. Everything else (the fighter, and helpers they call in such as Rush, Servbots, drones or the commandos) is shaded like the fighter by the stage lights.</p>
<p>The <b>Effect colours</b> box under the palette shows which colours are which. Swatches marked with a small ✦ star are effect colours.</p>
<h4>The buttons</h4>
<ul>
<li><b>Mark effect colours</b>: while it's on, clicking a swatch switches it between effect and body. Click a palette's number to switch the whole row. Clicking a pixel on the sprite switches the colour under it.</li>
<li><b>Show on sprite</b>: dims everything that is NOT an effect colour. Step through the frames to check that only the effects are bright.</li>
<li><b>Auto-detect</b>: guesses from the character's frames. Colours in outlined sprites (the fighter, helpers) count as body; long thin or outline-free sprites count as effects. Always check the result with Show on sprite.</li>
<li><b>Back to default</b>: the map that comes with the mod.</li>
</ul>
<h4>Where it's saved</h4>
<ul>
<li>Palette 0 (the fighter's main colours) is always body.</li>
<li>With the built-in colours loaded, your changes are saved for that character at once.</li>
<li>With a skin loaded, they're saved with the skin when you press <b>Save</b>. So a skin with very different colours can carry its own map.</li>
</ul>
<p>Changes show in the game from the next match.</p>`
  },
  { s: "Characters", t: "Editing pixels", k: "edit pixels pencil eraser pick colour brush pieces reset piece reset all pixels draw",
    b: `<p>Pixel editing is part of <b>Advanced</b> mode: if you don't see <b>Edit pixels</b>, click <b>✏️ Advanced</b> on the switch at the top of the sprite view.</p>
<p>Press <b>Edit pixels</b> (or <kbd>Tab</kbd> / <kbd>X</kbd>) to draw on the sprite. Press it again to go back to picking colours.</p>
<h4>The tools</h4>
<ul>
<li><b>Pencil</b> (<kbd>P</kbd>) and <b>Eraser</b> (<kbd>E</kbd>). The mouse wheel or <kbd>[</kbd> <kbd>]</kbd> changes the size; <b>Shape</b> is round or square.</li>
<li><b>Pick color</b> (<kbd>I</kbd>, or Alt-click) takes a colour from the sprite.</li>
<li><b>Select</b> (<kbd>M</kbd>) selects pixels to move, copy, rotate or save (see "Moving pixels and Saved pixels").</li>
</ul>
<p>The pencil draws with the first selected swatch.</p>
<h4>Pieces: why an edit shows on other frames</h4>
<p>The game builds every frame from shared <b>pieces</b> (head, arm, torso...). A normal pixel edit changes a piece, so it shows on every frame that uses that piece. That's handy for a scar or a logo: draw it once, it's everywhere.</p>
<p>But it has two limits. An edit must stay inside the piece's area, and a piece can only use the colours of its own palette row. If you draw with a colour from another row, the editor uses the closest colour of the right row and shows a note. To draw freely, use <b>Redraw this frame</b>.</p>
<ul>
<li><b>Show pieces</b> outlines the pieces.</li>
<li><b>Reset piece</b> (<kbd>R</kbd> over it) undoes every edit on the piece under the mouse.</li>
<li><b>Reset all pixels</b> removes every pixel edit.</li>
</ul>
<p>Remember to save the skin to keep your edits.</p>`
  },
  { s: "Characters", t: "Redraw this frame and Clear this frame", k: "redraw this frame free canvas clear frame rebuild from pieces bigger canvas discard redraw keep text direction words sign speech bubble backwards mirrored flip",
    b: `<p><b>Redraw this frame</b> gives one frame its own free canvas. You can then draw, move, rotate and paste pixels anywhere, in any palette row's colours. Only this frame changes. Its timing and hit boxes stay the same.</p>
<p>When you turn it on, the frame starts out looking exactly the same, so you can touch it up or start over. Moving pixels with the Select tool, pasting, or placing Saved pixels needs a free canvas: the editor asks to turn it on (or does it by itself, if you said so in ⚙ Settings).</p>
<h4>While a frame is redrawn</h4>
<ul>
<li><b>Rebuild from pieces</b>: start the canvas over from the pieces (with your piece edits).</li>
<li><b>Bigger canvas</b>: adds 16 pixels of room on every side, for a drawing bigger than the original.</li>
<li><b>Discard redraw</b>: deletes the redraw; the frame goes back to its pieces.</li>
</ul>
<h4>Clear this frame</h4>
<p>The bin button in the sprite view removes every pixel of the current frame so you can drop in your own sprite. The frame becomes a redrawn canvas. Ctrl+Z brings it back.</p>
<h4>Words and signs that must not turn backwards</h4>
<p>The game mirrors a character's picture when they turn around, so words drawn on it (a speech bubble, a sign, a shirt) would read backwards on one side. <b>Keep text direction</b> stops that. It is an <b>Advanced</b> tool: in Simple mode the button is hidden, but boxes you already saved keep working in the game.</p>
<ol>
<li>With <b>Face right</b> on, draw your words so they read correctly.</li>
<li>Click <b>Keep text direction</b> in the edit bar.</li>
<li>Drag a box around just the words. A green dashed box shows what is marked.</li>
<li>Is it on every frame? <b>Box on all redrawn frames</b> puts the same box at the same place on the character in each frame you redrew.</li>
<li>Save the skin.</li>
</ol>
<ul>
<li>The bubble or sign still changes sides with the character. Only what is inside the box keeps its direction.</li>
<li>Keep the box on a plain background: anything else inside it, like an outline or part of the character, turns with the words.</li>
<li>To check the other side, leave <b>Edit pixels</b> and turn <b>Face right</b> off: the preview shows the words as they look when the character faces left.</li>
<li><b>Remove boxes</b> clears the boxes on the current frame. Your drawing stays. A frame can have up to 8 boxes.</li>
<li>It only works on redrawn frames, not on plain pixel edits.</li>
</ul>
<h4>Redraw or edit pieces?</h4>
<ul>
<li>A detail that should be on <b>every</b> frame (a scar, a badge): edit the pieces, or use <b>📌 Pin to piece</b>.</li>
<li>A new pose, a new drawing, a whole new look: redraw the frame.</li>
</ul>
<p>In the <b>Frames</b> strip, changed frames are marked orange.</p>`
  },
  { s: "Characters", t: "Moving pixels, Saved pixels and Pin to piece", k: "select tool move rotate scale flip crop copy paste saved pixels stamps pin to piece overlap keep group",
    b: `<p>With <b>Edit pixels</b> on, pick <b>Select</b> (<kbd>M</kbd>). Drag a box around pixels, or switch the dropdown to <b>Shape (click points)</b> and click points around an odd shape.</p>
<h4>What you can do with a selection</h4>
<ul>
<li>Drag it to move it; arrow keys nudge 1 pixel (Shift: 8).</li>
<li><b>⟲ 90°</b> / <b>⟳ 90°</b> (<kbd>Q</kbd> / <kbd>W</kbd>), any angle with the <b>∠</b> slider or the blue knob, <b>Scale</b> in %.</li>
<li>Flip with ⇋ / ⇵ (<kbd>H</kbd> / <kbd>V</kbd>); <b>✂ Crop</b> (<kbd>C</kbd>) trims edges.</li>
<li>Ctrl+C / Ctrl+V copy and paste, also onto other frames.</li>
<li><b>Place</b> (<kbd>Enter</kbd>), <b>Cancel</b> (<kbd>Esc</kbd>), <b>Delete</b> (<kbd>Del</kbd>).</li>
<li><b>Keep group</b> (<kbd>G</kbd>): the selection keeps floating until you press Enter, even while you step through frames.</li>
</ul>
<p>Where moved pixels overlap others, the dropdown picks which shows: <b>New on top</b>, <b>Existing on top</b> or <b>Brighter on top</b> (<kbd>B</kbd> cycles).</p>
<h4>Saved pixels</h4>
<p>Press <b>Save</b> (or right-click the selection) to keep the pixels in the <b>Saved pixels</b> panel on the right. Drag one onto the sprite, or click it to place it in the middle. Double-click a name to rename it; ✕ deletes it.</p>
<h4>📌 Pin to piece</h4>
<p><b>Pin to piece</b> (Shift+Enter) puts the selected pixels onto the body pieces under them. They then appear on every frame that uses those pieces and move with them: a wound on the chest moves with the chest.</p>`
  },
  { s: "Characters", t: "The Frames strip, ghost frames and tracing", k: "frames strip filmstrip done next unfinished show repeats hide done ghost frames onion show original trace auto-fill",
    b: `<p>The <b>Frames</b> strip under the sprite shows the drawings of the current animation. Click one to jump to it.</p>
<h4>Keeping track of a big job</h4>
<ul>
<li>Orange = changed (redrawn, or uses an edited piece). Green = marked done. Grey = untouched.</li>
<li><b>✓ Done</b> (<kbd>D</kbd>) marks the current frame done or not done.</li>
<li><b>Next unfinished</b> (<kbd>N</kbd>) jumps to the next frame that isn't done, then on to the next animation.</li>
<li><b>Hide done</b> hides finished frames; <b>Show repeats</b> shows every step in play order, so a drawing used twice appears twice.</li>
</ul>
<h4>Drawing helpers</h4>
<ul>
<li><b>Ghost frames</b> (<kbd>O</kbd>): the previous (red) and next (blue) drawing faintly behind this one. Choose which ones, tinted or real colours, how strong, and whether they sit on top.</li>
<li><b>Show original</b> (<kbd>T</kbd>): the game's untouched sprite for this frame, faintly, to trace over. Shown in green, real colours or game colours. It can't be edited or picked from.</li>
</ul>
<h4>✨ Auto-fill from this frame</h4>
<p>Finished one frame? Auto-fill carries it over to the other frames of the animation. The editor compares how the original frames move (breathing, shoulders, arms) and moves your drawing the same way. You get a <b>draft</b> (a redraw) on each frame to touch up. Small moves like idles carry over well; big pose changes need more fixing.</p>
<p>Options: which frames to fill; <b>What to carry over</b> (<b>Whole drawing</b> for full reskins, <b>Only my changes</b> for added details, or <b>Auto</b>); <b>Max movement</b>; and <b>Fill gaps with the original pixels</b>. Ctrl+Z undoes the whole batch.</p>`
  },
  { s: "Characters", t: "How to: replace a frame with your own drawing", k: "how to replace frame own drawing import png drop sprite redraw tutorial",
    b: `<p>Here's the quickest way to swap one of the character's drawings for your own picture.</p>
<ol>
<li>In the <b>Sprite editor</b>, open the character and find the frame: pick the animation, then click the frame in the <b>Frames</b> strip.</li>
<li>Press the bin button (<b>Clear this frame</b>) in the sprite view. The frame is now an empty redrawn canvas.</li>
<li>Drag your PNG file from your computer onto the sprite. (Or press <b>Import image…</b> in the <b>Saved pixels</b> panel.)</li>
<li>In the <b>Import image</b> window:
<ul>
<li>Check that the background colour is listed under <b>These colors are transparent</b>. Click the image to add more colours.</li>
<li>Set <b>Scale</b> until your drawing is the size of the character. <b>Compare with character</b> shows the current frame faintly at game size to help.</li>
<li>Leave <b>Use the skin's colors (closest match)</b> picked, and tick the palette rows it may use.</li>
<li>Press <b>Continue</b>, click your sprite, then <b>Place on frame</b>.</li>
</ul></li>
<li>Drag it into place. Turn on <b>Show original</b> (<kbd>T</kbd>) to line the feet up with the old drawing. Press <kbd>Enter</kbd> to place it.</li>
<li>Press <b>Play</b> to see it in motion, then save the skin.</li>
</ol>
<p>The hit boxes stay those of the original frame, so keep your drawing about the same size and place. Many frames to replace? Use the <b>Sprite sheet wizard</b> instead.</p>`
  },
  { s: "Characters", t: "Importing images (the Import image window)", k: "import image png gif webp bmp transparent colours scale palette row replace closest match saved pixels place on frame",
    b: `<p>You can bring any picture into a character: press <b>Import image…</b> in the <b>Saved pixels</b> panel, or drop a PNG onto that panel or onto the sprite. PNG, GIF, BMP and WebP work.</p>
<h4>Step 1: colours</h4>
<ul>
<li><b>Scale</b>: shrink the image (100%, 50%, 33%, 25% or any value). It uses the nearest pixel, so hard edges stay hard.</li>
<li><b>These colors are transparent</b>: the background colour is found by itself; click the image to add or remove colours.</li>
<li><b>Use the skin's colors (closest match)</b>: every colour of the image is swapped for the closest colour of the palette rows you tick. Nothing else changes.</li>
<li><b>Replace palette row ... with the image's colors</b>: the image keeps its own colours by taking over a whole palette row (up to 15 colours; more are reduced). This changes every frame that uses that row.</li>
</ul>
<p><b>Compare with character</b> shows the character faintly at game size so you can judge the scale. <b>Follow mouse</b> (<kbd>F</kbd>) lets it follow the mouse or stay put.</p>
<h4>Step 2: picking sprites</h4>
<p>Click a sprite to select it, or drag a box around it (<b>Select the whole image</b> takes everything). Then:</p>
<ul>
<li><b>Save to Saved pixels</b>: keep it to use later.</li>
<li><b>Place on frame</b>: put it on the current frame.</li>
<li><b>Match sprites to frames (wizard)…</b>: for a sheet of many drawings.</li>
</ul>
<p>Pick as many as you like, then press <b>Done</b>.</p>`
  },
  { s: "Characters", t: "The sprite sheet wizard", k: "sprite sheet wizard import sheet match frames auto-match grid placement feet fit skip same as previous",
    b: `<p>The <b>Sprite sheet wizard</b> brings in a whole sheet of your drawings (or several frame images at once) and matches them to the character's frames, one frame at a time. Open it with <b>⬇ Import sheet</b> above the sprite.</p>
<h4>Settings (left side)</h4>
<ul>
<li><b>Frames to go through</b>: <b>This animation</b>, <b>All frames (incl. effects)</b> or a <b>Frame range</b>. <b>Show repeats</b> goes through every step in play order.</li>
<li><b>Find the sprites in the sheet</b>: <b>Separate sprites (automatic)</b>, with <b>Join gaps up to</b> and <b>Ignore bits under</b>, or a <b>Grid of equal cells</b> (columns × rows).</li>
<li><b>Placement</b>: <b>Fit to the original's shape</b>, <b>Feet: bottom centre on the original</b>, or <b>Keep the files' positions (grid)</b>. <b>Line up the bottoms</b> keeps the feet on the same row.</li>
<li><b>Similar sprites</b>: sorts the sheet's sprites by how much they look like the original frame. <b>Auto-match all frames</b> fills in every frame above the % you set. Check them afterwards.</li>
</ul>
<h4>Going through the frames</h4>
<ul>
<li>Click a sprite (or press <kbd>1</kbd>–<kbd>9</kbd>) to use it; <kbd>Enter</kbd> takes the best match. One sprite can be used for several frames.</li>
<li><b>Skip</b> (<kbd>S</kbd>) keeps the frame's original look; <b>Same as previous</b> (<kbd>R</kbd>); <b>Re-fit</b> (<kbd>F</kbd>).</li>
<li>Shift + arrows nudge this frame; Alt + Shift + arrows nudge every frame (add Ctrl for 8 pixels).</li>
<li><b>Ghosts</b> (<kbd>G</kbd>) and the view menu (<b>Overlay</b>, <b>Side by side</b>, <b>New only</b>, <b>Original only</b>) help you check.</li>
</ul>
<p>Press <b>Apply</b>. The sheet then stays in the <b>Sheets</b> tab of the right panel: open it to drag single sprites onto the sprite, or press <b>Match to frames…</b> to run the wizard again.</p>`
  },
  { s: "Characters", t: "Using AI-made art (Midjourney, Gemini and others)", k: "ai art midjourney gemini generated sprites background transparency tips",
    b: `<p>Pictures from AI image makers can be brought in like any other image, with a little preparation.</p>
<h4>When you make the picture</h4>
<ul>
<li>These tools usually can't make real transparency. Ask for a <b>plain, flat background</b> (white, grey or dark blue all work). The editor turns that colour see-through.</li>
<li>For several poses, ask for a sheet of <b>separate</b> figures with clear gaps between them, so each one is found on its own.</li>
<li>A side view of the whole body, feet visible, matches the game's sprites best.</li>
</ul>
<h4>Bringing it in</h4>
<ol>
<li>Drop the picture onto the sprite or the <b>Saved pixels</b> panel.</li>
<li>Make sure the background colour is under <b>These colors are transparent</b>. If a soft edge leaves a halo, click the halo colours in the image to add them too.</li>
<li>AI pictures are big: use <b>Scale</b> (often 25% or less) with <b>Compare with character</b> on, until the figure is about the character's size.</li>
<li><b>Use the skin's colors (closest match)</b> keeps the character's colours. <b>Replace palette row</b> keeps the picture's own colours, but changes every frame that uses that row.</li>
<li>One pose: <b>Place on frame</b>. Many poses: <b>Match sprites to frames (wizard)…</b>.</li>
</ol>
<p>Expect some touching up with the pencil: AI pictures have many more colours than a sprite can hold and soft edges the game doesn't have.</p>`
  },
  { s: "Characters", t: "Exporting frames and sprite sheets as PNG", k: "export png frame animation sprite sheet whole character original modified palettes columns rows label file name",
    b: `<p><b>⬆ Export</b> above the sprite saves frames as PNG images, so you can work on them in other drawing software.</p>
<h4>The choices</h4>
<ul>
<li><b>Which version</b>: <b>Original</b> (the game's own sprite and colours) or <b>Modified</b> (your current colours, pixel edits and redrawn frames).</li>
<li><b>What</b>: <b>This frame</b>, <b>This animation (sprite sheet)</b> (tick <b>Include repeated frames</b> for every step in play order), or <b>Whole character</b> (a sheet of every frame, effects included).</li>
<li><b>Palettes</b>: only take frames that use the ticked palette rows, or only those rows' pixels. With everything ticked nothing is filtered. When a filter leaves frames out, a .txt file lists which frame is in which cell.</li>
<li><b>Sheet layout</b>: <b>Columns</b> and <b>Rows</b>, or leave them empty for automatic.</li>
<li><b>Label each frame with its frame number</b>, and a <b>File name</b>.</li>
</ul>
<p>The images have a transparent background, 1 pixel per game pixel, facing the way <b>Face right</b> is set. On sheets every cell is the same size and the feet sit at the same spot in each cell, so the frames line up in any sprite editor. Very big sheets are split into several files.</p>
<h4>A round trip</h4>
<ol>
<li>Export <b>This animation</b> as a sheet.</li>
<li>Draw over it in your own software, keeping each drawing in its cell.</li>
<li>Bring it back with <b>⬇ Import sheet</b>, pick <b>Grid of equal cells</b> with the same columns and rows, and <b>Keep the files' positions (grid)</b>.</li>
</ol>`
  },
  { s: "Characters", t: "The Moves page and frame data", k: "moves page frame data startup active recovery total timeline find a move only moves that hit speed taunt",
    b: `<p>The <b>Moves</b> page lists every move of the character by name, grouped (standing, jumping, crouching, standing punches, standing kicks and so on). Each row shows the move's game number and its frame data, for example "hits f5–7 · 30f": the attack box is out on frames 5 to 7, and the whole move lasts 30 frames. The game runs at 60 frames a second.</p>
<h4>Finding a move</h4>
<ul>
<li>Type in <b>Find a move</b> (LP, jump, taunt...).</li>
<li>Tick <b>Only moves that hit</b> to list only animations with an attack box.</li>
</ul>
<h4>Watching it</h4>
<ul>
<li><b>Play</b> (<kbd>Space</kbd>), ◀ ▶ (arrow keys) step by step, and <b>Speed</b>: 1×, ½×, ¼× or 0.1×.</li>
<li><b>Boxes</b> (<kbd>H</kbd>) and <b>Throw boxes</b> show or hide the boxes.</li>
</ul>
<h4>The timeline</h4>
<p>The bar above the list shows the move's steps; each one's width is how long it is shown. Grey = startup, red = attack box out, blue = recovery. Click a step to jump to it; hover it for its frames.</p>
<h4>The Move panel (right)</h4>
<p>It shows the move's name and its frame data in four numbers:</p>
<ul>
<li><b>startup</b>: frames before the attack box comes out.</li>
<li><b>active</b>: frames the attack box is out.</li>
<li><b>recovery</b>: frames after it, until the move ends.</li>
<li><b>total</b>: the whole move.</li>
</ul>
<p>Below that are the boxes of the step being shown (<b>This step</b>) and a table of <b>All steps</b>. The ? marks explain each column.</p>`
  },
  { s: "Characters", t: "How to: check a move's hitboxes", k: "how to check hitbox hurtbox hit box hurt box colours attack throw throwable reach",
    b: `<p>Want to know why a move beats another, or where a character can be hit? Here's how to look.</p>
<ol>
<li>Open the <b>Moves</b> page and pick the character.</li>
<li>Find the move in the list (type its name in <b>Find a move</b>) and click it.</li>
<li>Make sure <b>Boxes</b> is ticked (<kbd>H</kbd>). Tick <b>Throw boxes</b> for throws.</li>
<li>Set <b>Speed</b> to ¼× or 0.1× and press <b>Play</b>. Or step with the arrow keys and watch the boxes change.</li>
<li>Click the red part of the timeline to jump straight to the frames where the move hits.</li>
</ol>
<h4>What the colours mean</h4>
<ul>
<li><b>Red</b>, attack: the part of the move that hits. Only out on the active frames.</li>
<li><b>Blue</b>, hurt: where the character can be hit. If an opponent's red box touches one, the hit lands. Usually head, body and legs, often with an extra box for a limb that sticks out.</li>
<li><b>Purple</b>, throw reach: how far a throw grabs.</li>
<li><b>Yellow</b>, throwable: where the character can be grabbed.</li>
</ul>
<p>The white cross marks the feet. In the <b>This step</b> table, <b>Forward</b> / <b>Up</b> are a box's centre measured from the feet, and <b>Width</b> / <b>Height</b> its size, in sprite pixels.</p>
<p>The boxes also show in the Sprite editor's <b>Moves</b> and <b>Animations</b> views.</p>`
  },
  { s: "Characters", t: "Changing hit and hurt boxes", k: "edit boxes hitbox hurtbox add attack hurt throwable save boxes game's boxes box set record change every step",
    b: `<p>On the <b>Moves</b> page you can change the boxes, not just look at them.</p>
<h4>Editing</h4>
<ol>
<li>Pick a move and step to a frame (timeline or arrow keys).</li>
<li>Drag a box on the sprite to move it. Drag an edge or corner to resize it. Or type <b>Forward</b>, <b>Up</b>, <b>Width</b> and <b>Height</b> in the <b>This step</b> table.</li>
<li><b>+ Hurt</b>, <b>+ Attack</b> and <b>+ Throwable</b> add a box to the step (up to 4 hurt, 2 attack and 2 throwable). ✕ removes one.</li>
<li>Press <b>Save boxes</b>. It shows a * while there are unsaved changes.</li>
</ol>
<h4>One step or many</h4>
<p>The game doesn't keep boxes per step. Each step points to a numbered <b>box set</b> (the <b>Record</b> column in <b>All steps</b>), and many steps share one. Hover a number to see how many steps use it.</p>
<ul>
<li>Normally an edit changes only the step shown: it gets its own copy of the set first.</li>
<li>Tick <b>Change every step with this box set</b> to change the set itself, and with it every step that uses it.</li>
</ul>
<h4>Good to know</h4>
<ul>
<li>The game uses the new boxes from the next match (Versus / Training), for <b>every skin</b> of the character.</li>
<li><b>Game's boxes</b> puts back the original boxes for every move of the character. Press <b>Save boxes</b> afterwards to keep that.</li>
<li>An attack box added to a move that doesn't attack may do nothing, or hit with whatever attack ran last.</li>
<li>Switching character with unsaved box changes asks first.</li>
</ul>`
  },
  { s: "Characters", t: "The Sounds page: listen and give a skin its own sounds", k: "sounds voice clips sound effects replace audio wav mp3 ogg shared sounds preview volume skin",
    b: `<p>The <b>Sounds</b> page lists all of the character's voice clips and sound effects. Each row has its number (the game's sound number for this character), its length and a picture of the sound. Press ▶ to listen; <b>Preview volume</b> sets how loud.</p>
<p>Tick <b>Shared sounds</b> to also list the sounds every character shares (hits, blocks, the announcer...). Those can only be listened to.</p>
<h4>Giving a skin its own sounds</h4>
<ol>
<li>In the <b>Skins</b> box on the right, click one of the character's skins (or save one first). Sounds always belong to a skin.</li>
<li>On a sound's row, press <b>Replace…</b> and pick an audio file, or drop the file onto the row. Anything your browser can play works (wav, mp3, ogg, flac, m4a...).</li>
<li>The row now says <b>Your sound</b>. The second ▶ plays yours; <b>✕ Remove</b> goes back to the game's.</li>
</ol>
<p>In a match, a fighter wearing that skin plays your sound instead of the game's. Other skins of the character keep the normal sounds.</p>
<p>Good to know:</p>
<ul>
<li>Sounds are stored as mono and cut to 20 seconds at most.</li>
<li>Listen to the game's sound first to find the right slot: the same voice line can appear at several numbers.</li>
<li>Sound replacements aren't included when you export a skin as a package.</li>
</ul>`
  },
  { s: "Characters", t: "The Character art page: portraits and icons", k: "character art versus hexagon winner portrait select portrait life-bar icon name plate upload crop png download",
    b: `<p>The <b>Character art</b> page shows the pictures the game uses for the character, each on its own card. <b>2×</b> shows them at twice their size, and <b>⬇ PNG</b> saves any of them at its real size.</p>
<h4>The cards</h4>
<ul>
<li><b>VERSUS screen</b>: the hexagon on the VERSUS screen before a match (128×128).</li>
<li><b>Winner screen &amp; character select</b>: the big portrait on the winner screen (256×256). Transparent parts show the background.</li>
<li><b>Character select portrait</b>: the tall strip on the character select banner (64×256). Without your own, it's made from your winner portrait by itself; <b>Make from winner art…</b> lets you crop it yourself.</li>
<li><b>Life-bar icon</b>: the face next to the life bar in a match (32×32).</li>
<li><b>Name plate and more icons</b>: shown for reference, not replaceable yet.</li>
<li><b>Large VERSUS art (unused)</b>: in the game's files but never shown; handy as a reference.</li>
</ul>
<h4>Giving a skin its own art</h4>
<ol>
<li>Load one of the character's skins in the <b>Skins</b> box (or save one first). Art belongs to a skin.</li>
<li>Press <b>Upload your art…</b> on a card and pick an image.</li>
<li>In <b>Fit your image</b>: drag to move it, zoom with the slider or the mouse wheel. <b>Fill</b> fills the area, <b>Whole image</b> shows all of it, <b>Mirror</b> flips it. On the VERSUS card, the darkened part outside the hexagon isn't shown in the game.</li>
<li>Press <b>Save for this skin</b>.</li>
</ol>
<p>In a match, a fighter wearing that skin shows your art. <b>Replace…</b> changes it, <b>Remove</b> goes back to the game's. Art isn't included when you export a skin as a package.</p>`
  },
  { s: "Characters", t: "Sharing skins (packages)", k: "share skins export import package mvc2pkg zip download friends",
    b: `<p>Skins can be shared as a <b>package</b>: a <code>.mvc2pkg</code> file that anyone with the Party Edition can import.</p>
<h4>Exporting</h4>
<ul>
<li><b>One skin</b>: in the Sprite editor's <b>Skins</b> box, click the ⇩ on the skin. The file goes to your downloads.</li>
<li><b>A team</b>: on the <b>Presets</b> page, a team's <b>Export…</b> saves the team together with the skins of yours it wears.</li>
<li><b>Everything</b>: on the Stage editor's <b>All stages</b> page, <b>Export everything…</b> saves your stages, songs, skins (of every character) and presets in one file. You choose what goes in.</li>
</ul>
<h4>Importing</h4>
<ol>
<li>Press <b>Import package…</b> in the header of the <b>Skins</b> box (or on the Stage editor's <b>All stages</b> page).</li>
<li>Pick the <code>.mvc2pkg</code> file.</li>
<li>A list shows what's inside. Tick what you want and press <b>Import ticked items</b>.</li>
</ol>
<p>Nothing of yours is replaced. If a skin's name is already taken, the new one comes in with "imported" added to its name (and a team in the same package wears that one). A skin you already have, exactly the same, is left out. A character that already has 100 skins can't take more: delete one first.</p>
<h4>What a skin package holds</h4>
<p>The skin's colours, pixel edits, redrawn frames, its own effect colours and its hyper background. Not included yet: the skin's sound and art replacements. Box changes from the Moves page aren't part of a skin either.</p>
<p>A <code>.mvc2pkg</code> is an ordinary zip file, so any zip tool can open it.</p>`
  },
]);
