GUIDE_PARTS.push(...[
  { s: "Stage editor: basics", t: "The stage editor at a glance", k: "overview custom stages build stage start introduction layers stage tab triggers lighting", b: `<p>The <b>Stage editor</b> (under <b>Stages</b> in the menu) is where you build your own stages for the game. A stage is a stack of <b>layers</b>: pictures, pixel art you paint yourself, animations and 3D models, each placed at a depth so the far ones move slowly and the near ones move fast as the camera pans.</p>
<p>The editor has two screens:</p>
<ul>
<li><b>All stages</b>: every custom stage as a card with its picture, in fold-out groups. Open, duplicate, share, hide or delete stages here. (The Danger Room Simulator isn't listed: its settings are on the <b>Danger Room</b> page.)</li>
<li><b>The stage itself</b>: a live preview in the middle and a panel on the right with four tabs: <b>Layers</b>, <b>Stage</b>, <b>Lighting &amp; effects</b> and <b>Triggers</b>.</li>
</ul>
<p>A typical session:</p>
<ol>
<li>Press <b>+ New stage</b> (or click a stage card to open it).</li>
<li>Add layers with <b>+ Add layer</b> on the <b>Layers</b> tab and place them with Depth, X, Y and Scale.</li>
<li>Check it in the <b>Regular</b> and <b>Hero Clash</b> views of the preview.</li>
<li>Set its name, music and where it shows on the <b>Stage</b> tab.</li>
<li>Press <b>Save</b> (<kbd>Ctrl</kbd>+<kbd>S</kbd>). If a match is running, <b>▶ Load in match</b> shows it in the game at once.</li>
</ol>
<p>In the game, custom stages are on the stage selector's <b>CUSTOM</b> tab (<kbd>LB</kbd> / <kbd>RB</kbd> switch tabs), unless you put them under another tab.</p>
<p>Lights, haze, triggers, floor breaks, platforms and 3D model details have their own sections in this guide.</p>` },

  { s: "Stage editor: basics", t: "Finding your stages (All stages)", k: "overview list search find group by tab where it plays a-z cards open back home", b: `<p>When you open the <b>Stage editor</b> you see <b>All stages</b>: a card for every custom stage, with its stage-selector picture, its name and a few badges.</p>
<ul>
<li><b>Find a stage</b>: type part of a name to show only the stages that match. The count next to it says how many are shown (for example "4 of 40 stages").</li>
<li><b>Group by</b>: <b>Stage selector tab</b> (the tab the stage shows under in the game), <b>Where it plays</b> (everywhere, Hero Clash only, regular matches only) or <b>Nothing (A-Z)</b>. The editor remembers your choice.</li>
<li>Each group is a fold-out and starts folded: click its title to open it. While you type in <b>Find a stage</b>, every group with a match opens by itself.</li>
</ul>
<p>The badges on a card tell you at a glance:</p>
<ul>
<li><b>in a match</b>: the match running in the game is on this stage.</li>
<li><b>Hero Clash only</b> / <b>Regular only</b>: where it is offered.</li>
<li>Another tab's name (for example <b>MVC2</b>): it also shows under that tab.</li>
<li>How many layers it has.</li>
<li><b>disabled</b>: hidden from the game's stage selector.</li>
<li><b>🔒 tuned</b>: a locked stage (see "Locked stages").</li>
</ul>
<p>Click a card to open the stage. <b>← All stages</b> at the top left of the editor brings you back; if you have unsaved changes, the editor asks whether to save them first.</p>
<p>The card picture is the stage's thumbnail. To pick it yourself, open the stage, move the preview to a view you like and press <b>⋯</b> &gt; <b>Use as thumbnail</b> at the right end of the top bar (pause the timeline first to pick a moment of the animations). <b>↺ Default thumbnail</b> in the same menu goes back to the default: the whole stage as Hero Clash shows it. Every thumbnail keeps only the top three quarters of the view, because in the game the Hero Clash player panel covers the bottom.</p>` },

  { s: "Stage editor: basics", t: "Stage card menu: duplicate, export, disable, delete", k: "copy stage clone hide stage remove stage re-enable three dots menu", b: `<p>Every card on <b>All stages</b> has a <b>⋯</b> button in its corner with these actions:</p>
<ul>
<li><b>Duplicate</b>: makes a full copy of the stage and its pictures, named "&lt;name&gt; (copy)". Use it to try ideas without touching the original. A copy of a locked stage is unlocked, so it is yours to change.</li>
<li><b>Export…</b>: saves the stage as a <code>.mvc2pkg</code> file to share (see "Sharing stages as packages").</li>
<li><b>Disable</b>: hides the stage from the game's stage selector but keeps it. The card turns grey and says <b>disabled</b>. <b>Re-enable</b> in the same menu brings it back.</li>
<li><b>Delete…</b>: removes the stage and its pictures for good. The editor asks first, and asks a second time for a locked stage. This can't be undone, so export or duplicate first if you might want it back.</li>
</ul>
<p>An open stage can also be deleted with <b>⋯</b> &gt; <b>Delete stage</b> at the right end of the editor's top bar.</p>
<p>Tip: Disable is the safe way to tidy up the stage selector. Nothing is lost and you can still edit the stage.</p>` },

  { s: "Stage editor: basics", t: "Locked stages and unlocking", k: "lock unlock tuned for party edition keep locked lock again protected stage", b: `<p>Some stages are <b>locked</b>: they were tuned for Party Edition and may hold fixes that make them work right in the game. A locked stage shows <b>🔒 tuned</b> on its card, and when it is open the top bar says <b>🔒 Locked: tuned for Party Edition</b> with an <b>Unlock…</b> button.</p>
<p>You can still look around a locked stage: select layers, play the timeline, switch views and move the camera.</p>
<p>If you change anything (a value, a slider, dragging a layer, saving a painted picture), a popup appears:</p>
<ul>
<li><b>Keep locked</b> puts the stage back as it was.</li>
<li><b>Unlock and edit</b> keeps your change. The unlock is saved with your next <b>Save</b>.</li>
</ul>
<h4>Unlocking and locking again</h4>
<ul>
<li><b>Unlock…</b> in the top bar unlocks the stage and saves at once. The bar then says <b>🔓 Unlocked (tuned stage)</b>.</li>
<li><b>Lock again</b> in the same place locks it again (also saved at once).</li>
</ul>
<p>Prefer not to touch the original? Use <b>⋯</b> &gt; <b>Duplicate</b> on its card: the copy is unlocked and you can change it freely.</p>` },

  { s: "Stage editor: basics", t: "Example stages: one feature each", k: "example stages test tab open example button learn sample demo template how is it made not installed", b: `<p>The mod comes with small example stages. Each one shows a single feature by itself, with a sign that says what it is, so you can see how it's done and copy it.</p>
<h4>Open one</h4>
<ul>
<li>Press <b>Open example</b> next to a feature: at the top of the <b>Layers</b>, <b>Lighting &amp; effects</b> and <b>Triggers</b> tabs, in several parts of the <b>Stage</b> tab, and in a layer's <b>Keyframes &amp; parent</b> section.</li>
<li>Press <b>Open example</b> in a guide article like this one.</li>
<li>Or find them on <b>All stages</b> in the <b>TEST</b> group. In the game they are on the stage selector's <b>TEST</b> tab.</li>
</ul>
<h4>Learn from one</h4>
<ol>
<li>Open it and watch it in the <b>Regular</b> and <b>Hero Clash</b> views. If it uses triggers, press <b>▶ Round</b> on the <b>Triggers</b> tab.</li>
<li>Click its layer cards to see their settings.</li>
<li>To try your own changes, duplicate the stage first (the menu on its card on <b>All stages</b>), so the example stays as it was.</li>
<li>To use a part in your own stage, open your stage and pick <b>+ Add layer</b> &gt; <b>From another stage</b>.</li>
</ol>
<p>If the editor says an example isn't installed, run the Party Edition installer again and tick <b>Example stages</b>.</p>
<h4>All the examples</h4>
<div data-examples></div>` },
  { s: "Stage editor: basics", t: "Making a new stage", k: "create new stage blank start first stage name built on", b: `<ol>
<li>On <b>All stages</b>, press <b>+ New stage</b>.</li>
<li>Type a name and press OK.</li>
<li>The new stage opens: a white background, a light grey floor and no layers yet.</li>
</ol>
<p>Next steps:</p>
<ul>
<li>Add your first layers with <b>+ Add layer</b> on the <b>Layers</b> tab. A good order is far to near: the sky (Depth -10 or lower), then far scenery, walls and props (-1 to -5), and things in front of the fighters (above 0).</li>
<li>On the <b>Stage</b> tab set the <b>Background</b> colour (what shows where no layer covers), the floor and the music.</li>
<li><b>Built on</b> (top bar) is the MvC2 stage your stage is built on. The game loads it behind the scenes for its camera, stage width (walls) and default music; its scenery is replaced by yours. New stages are built on Training.</li>
</ul>
<p>Press <b>Save</b> when you want the game to see it. A new stage shows under the <b>CUSTOM</b> tab of the game's stage selector.</p>
<p>Tip: the sizes above the layer list help when you draw pictures for a stage: the normal camera shows about <b>291 x 218</b> fighter pixels, the whole Hero Clash view about <b>873 x 655</b>.</p>` },

  { s: "Stage editor: basics", t: "Saving, undo and redo", k: "save ctrl+s unsaved changes undo redo ctrl+z ctrl+y lose changes reload", b: `<p>Your changes stay in the editor until you press <b>Save</b> (or <kbd>Ctrl</kbd>+<kbd>S</kbd>). While something isn't saved, the top bar shows <b>● Unsaved changes</b>. The game always uses the saved version.</p>
<ul>
<li><b>↶ Undo</b> (<kbd>Ctrl</kbd>+<kbd>Z</kbd>) and <b>↷ Redo</b> (<kbd>Ctrl</kbd>+<kbd>Y</kbd> or <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>Z</kbd>) step through your changes, including deleted layers.</li>
<li>If you leave the stage (<b>← All stages</b>) with unsaved changes, the editor asks: OK saves, Cancel then asks whether to throw them away.</li>
<li>Closing or reloading the browser tab with unsaved changes makes the browser warn you.</li>
</ul>
<p>Saving also refreshes the stage's picture on <b>All stages</b> and on the game's stage selector. If a match in the game is on this stage, it shows your save straight away (see "Trying a stage in a running match").</p>
<h4>One thing to watch</h4>
<p>Saving writes the whole stage as the editor has it. If the stage was changed somewhere else in the meantime (in another editor tab, for example), reload the editor page before you save, or your save puts back the older version.</p>` },

  { s: "Stage editor: basics", t: "The preview: Regular and Hero Clash views", k: "preview view regular hero clash 3d camera slider timeline preview heroes player panel cyan box red lines screen shape 4:3 16:9 full wide", b: `<p>The bar above the preview switches between views:</p>
<ul>
<li><b>Regular</b>: the normal game camera. Drag on the view or use the <b>Camera</b> slider to pan left and right.</li>
<li><b>Hero Clash</b>: Hero Clash's zoomed-out camera showing the whole stage. A cyan dashed box shows the widest view the camera allows (<b>Max width</b>) and red lines mark the stage's ends (<b>Stage width</b>). The bottom shows an example of the 6-player panel, so you can see what it covers: keep anything important above it.</li>
<li><b>3D</b>: a free camera around the stage, covered in the 3D section of this guide.</li>
</ul>
<p>Every stage must look right in both Regular and Hero Clash, so check both often.</p>
<h4>Screen shape</h4>
<p>Pick <b>Full 4:3</b> or <b>Wide 16:9</b> to match the game's Display setting: Full 4:3 is MvC2's own screen, Wide 16:9 is the same picture stretched to fill a wide screen.</p>
<h4>Preview heroes</h4>
<p>The <b>Heroes</b> button at the right of the bar opens a small window with the fighters standing in the preview, so you can judge sizes and colours against real fighters. Pick each one's character and skin, press <b>+ Add hero</b> for more (up to six, as in a match) or <b>✕</b> to take one out. They are never saved with the stage.</p>
<h4>Timeline</h4>
<p>Under the preview: play / pause (<kbd>Space</kbd> while the mouse is over the view), <b>⏮</b> back to 0, a slider to see any moment of the stage's animations, and the speed (¼× to 2×).</p>
<p>On a stage with a breaking floor, <b>Preview floor</b> (Stage tab &gt; <b>Advanced</b> &gt; Breaking floor) shows the stage as it looks after that many breaks. It is for the preview only and is never saved; floor breaks have their own section in this guide.</p>
<p>The readouts in the top right corner show how fast the preview draws and, on stages with 3D models, how many model vertices it uses.</p>` },

  { s: "Stage editor: basics", t: "Follow camera (Hero Clash)", k: "follow camera hero clash moving camera zoom fighters anchor blue markers mouse wheel", b: `<p>The Hero Clash view normally shows the whole arena. <b>Follow camera</b> makes the view move like the game's real Hero Clash camera, which follows the fighters and zooms in when they are close together. That is how players will usually see your stage.</p>
<ol>
<li>Switch the preview to <b>Hero Clash</b>.</li>
<li>Press <b>Follow camera</b>.</li>
<li>Drag a preview hero sideways or up, as if it jumped. The camera moves and zooms out to fit everyone, the same smooth way as in a match.</li>
<li>Drag anywhere else in the view to move them all. The camera stops at the arena's edges.</li>
<li>Drag one of the blue markers, or turn the mouse wheel, to spread the fighters apart or bring them together. The camera zooms out to fit them (up to the stage's widest view) and back in when they're close (1.7x at the closest).</li>
<li><b>Reset positions</b> in the <b>Heroes</b> window puts everyone back on the ground.</li>
</ol>
<p>The numbers at the top left show the camera's zoom and position.</p>
<p>Use it to check props, ceilings and front pieces at every zoom: close together, the game shows far less of the stage than the whole-arena view.</p>
<p><kbd>Shift</kbd>+drag still moves the selected layer. Press <b>Follow camera</b> again to go back to the whole arena.</p>
<p>On the <b>Stage</b> tab, <b>◀ Camera at the left end</b> and <b>Camera at the right end ▶</b> show the view zoomed all the way out at each end of the stage, where the most background shows.</p>` },

  { s: "Stage editor: basics", t: "Finding a layer by clicking it (Pick layer)", k: "pick layer select click preview find which layer cycle behind overlap crosshair", b: `<p>On a stage with many layers, <b>Pick layer</b> finds the one you are looking at.</p>
<ol>
<li>Press <b>Pick layer</b> above the preview (in the Regular or Hero Clash view).</li>
<li>Click anything in the preview. The front layer at that spot is selected, and the <b>Layers</b> panel scrolls to its card.</li>
<li>Click the same spot again to get the layer behind it. Each click goes one layer further back, then starts again at the front.</li>
<li>Press <b>Pick layer</b> again to turn it off.</li>
</ol>
<p>See-through parts of a picture don't count, so you can click through a hole in a front layer. Hidden layers are never picked. While it is on, dragging still moves the view and <b>Shift</b>+drag still moves the selected layer. To drag collision boxes or spawn points, turn it off first.</p>
<p>Tip: pause the timeline first if the layer you want is moving.</p>` },
  { s: "Stage editor: basics", t: "Looking around the whole stage (Free pan)", k: "free pan unlocked camera drag anywhere zoom wheel look outside view", b: `<p><b>Free pan</b> lets you look at parts of the stage the game's camera never shows, such as a big moving layer on its way in, or the edges of a wide picture.</p>
<ol>
<li>Press <b>Free pan</b> above the preview (in the Regular or Hero Clash view).</li>
<li>Drag the view to move it anywhere: left, right, up or down, with no limits.</li>
<li>Turn the mouse wheel to zoom in and out.</li>
<li>Double-click the view to jump back to where you started.</li>
<li>Press <b>Free pan</b> again to go back to the game's camera.</li>
</ol>
<p>Tip: pause the timeline at a moment and free-pan to see where moving layers are at that time.</p>` },

  { s: "Stage editor: basics", t: "Layers: what they are and how depth works", k: "layer types picture image pixel animated model depth parallax behind in front fighters", b: `<p>A stage is built from layers. Each one has a <b>Depth</b>:</p>
<ul>
<li><b>Below 0</b>: behind the fighters. The further back, the less it moves as the camera pans (a sky at -80 barely moves).</li>
<li><b>Above 0</b>: in front of the fighters (it moves faster than they do).</li>
<li>0 itself is the floor's own place and is skipped.</li>
</ul>
<p>Depth goes from -100 to 10. A picture keeps its size on screen at any depth, so moving a layer back doesn't shrink it; it only changes how it moves with the camera.</p>
<h4>Kinds of layers</h4>
<p><b>+ Add layer</b> on the Layers tab opens a menu:</p>
<ul>
<li><b>🖼 Image layer</b>: from a picture (PNG, JPG, WEBP...). Pick several pictures at once, or an animated GIF, to get an animated layer.</li>
<li><b>✎ Pixel layer</b>: an empty picture to draw on in the pixel editor.</li>
<li><b>🧊 Model layer</b>: a 3D model (OBJ) with its textures.</li>
<li><b>⇪ From another stage</b>: copies layers from one of your other stages.</li>
</ul>
<p>A new image layer starts at Depth -3. Big pictures are first sized to about a screen and a half wide; small pixel art comes in at the fighters' pixel size. Pictures bigger than 2048 x 2048 are scaled down to fit.</p>
<p>Image layers come in two kinds, shown on the card: <b>Pixel layer</b> (pixel art drawn at the fighters' pixel size, editable pixel by pixel) and <b>Painting</b> (a big picture, more than 640 pixels wide or tall). A painting can't be edited pixel by pixel until you press <b>Convert to pixel layer</b>, which shrinks it to its size on screen.</p>` },

  { s: "Stage editor: basics", t: "Pixel layers and the pixel editor", k: "paint draw pixel art editor pencil eraser fill palette frames saved pixels canvas size convert", b: `<p>To paint your own pixel art, add <b>+ Add layer</b> &gt; <b>✎ Pixel layer</b>. The editor asks for its size in fighter pixels (873 x 655 fills the whole Hero Clash view; the normal camera shows about 291 x 218 of it). To paint on an existing picture, use the card's <b>⋯</b> &gt; <b>✎ Edit pixels</b>.</p>
<h4>Tools</h4>
<p>Pencil (<kbd>P</kbd>), Eraser (<kbd>E</kbd>), Fill (<kbd>G</kbd>), Line (<kbd>L</kbd>), Rectangle (<kbd>R</kbd>, <kbd>Shift</kbd> for filled), Pick colour (<kbd>I</kbd>), Select / move (<kbd>S</kbd>) and Shade (<kbd>H</kbd>: left button darkens, right button lightens). <kbd>[</kbd> and <kbd>]</kbd> change the brush <b>Size</b>; the mouse wheel zooms; <kbd>Space</kbd>+drag or the middle mouse button pans. <kbd>Shift</kbd>+click draws a straight line from the last point.</p>
<h4>Palette and saved pixels</h4>
<ul>
<li>The <b>Palette</b> bar belongs to the stage: <b>+ Colour</b> adds the current colour, <b>From picture</b> grabs the colours in use, <b>Sort</b> orders them. Keys <kbd>1</kbd>-<kbd>9</kbd> pick the first nine.</li>
<li><b>Saved pixels</b>: select pixels, then <b>Save selection</b> (or right-click the selection). Drag a saved piece onto the picture, or click it to place it.</li>
</ul>
<h4>Frames</h4>
<p>The <b>Frames</b> bar turns a pixel layer into an animation: <b>⧉ Copy</b> adds a copy of the current frame (the usual way to start the next one), <b>+ Empty</b> adds a blank one, <b>Time</b> sets how long a frame shows, <b>▶ Play</b> previews it, and <b>Ghost frames</b> shows the frames before and after through the current one.</p>
<p><b>Canvas size…</b> changes the picture's size. Press <b>Save</b> to keep your work, or <b>Close</b> to leave.</p>` },

  { s: "Stage editor: basics", t: "Animated layers", k: "animation frames gif frame time play once several animations named animation sheet", b: `<p>An animated layer shows a series of pictures (frames) one after another: flags waving, fire, a crowd, rain splashes.</p>
<h4>Making one</h4>
<ul>
<li><b>+ Add layer</b> &gt; <b>🖼 Image layer</b> and pick several pictures at once (frame1, frame2...), or one animated GIF.</li>
<li>Or draw the frames yourself in the pixel editor's <b>Frames</b> bar.</li>
</ul>
<p>The card then shows <b>Animated · N frames</b>.</p>
<h4>Timing</h4>
<ul>
<li><b>Frame time</b> on the card sets how long every frame shows, in milliseconds (1000 = one second).</li>
<li>To give frames different times, open <b>✎ Edit pixels</b> and set each frame's <b>Time</b>. The card then shows <b>Frame time*</b>.</li>
<li><b>Play once</b> plays the animation a single time and stays on the last frame. A trigger can start it over.</li>
</ul>
<p>Tip: to replace the pictures but keep the timing, use <b>⋯</b> &gt; <b>🖼 Replace image…</b> with a picture the same size as the old one.</p>
<h4>Several animations on one layer</h4>
<p>A layer can also hold named animations of movement (keyframes) that a trigger starts during a round. You make them in the card's <b>Keyframes &amp; parent</b> section under <b>Animation</b> &gt; <b>+ New animation…</b>. See the keyframes and triggers sections of this guide for details.</p>` },

  { s: "Stage editor: basics", t: "Model layers (in brief)", k: "3d model obj textures vertices budget model card turn tilt roll", b: `<p>A <b>model layer</b> is a real 3D object (an OBJ file) in your stage. Use models for things the panning camera should turn around: big buildings, machines, creatures, bridges.</p>
<ol>
<li><b>+ Add layer</b> &gt; <b>🧊 Model layer</b>.</li>
<li>Pick the .obj file. Pick its pictures in the same file window: a picture named ..._normal or _nrm becomes the normal map, ..._height, _bump or _disp the height map, any other picture the colour texture.</li>
</ol>
<p>A model card has the same Depth, X, Y and Scale as a picture layer, plus <b>Z nudge</b>, <b>Turn</b>, <b>Tilt</b>, <b>Roll</b>, <b>Stage light</b> and sections for <b>Textures</b>, <b>Loose parts</b> and <b>Keyframes &amp; parent</b>.</p>
<h4>Watch the budget</h4>
<p>On stages with models, the top-right corner of the preview shows "models: X / 66,000 vertices". It turns red when the stage uses more than the game can draw in a frame; then the game skips the nearest models, and their cards say so. Hidden layers don't count; on two-sided models the triangles facing away count too.</p>
<p>Everything else about models (textures, Blender round trips, keyframes, parents, waves and pulses) is in the 3D models section of this guide.</p>` },

  { s: "Stage editor: basics", t: "Finding a setting, a bigger preview, full screen", k: "find setting search bigger preview larger resize drag corner full screen fullscreen window fold section panel", b: `<ul>
<li><b>Find a setting</b> (top of the panel on the right): type part of a name (haze, platform, shadow) and pick it from the list. The panel opens at it. Layer settings open on the selected layer, so click a layer card first.</li>
<li><b>Bigger or smaller preview</b>: drag the striped corner at its bottom right. It keeps its shape, and the editor remembers the size. Double-click the corner: as big as fits.</li>
<li><b>⛶</b> (<b>Full screen</b>, right end of the top bar): the stage editor takes the whole screen, without the menu on the left. <kbd>Esc</kbd> or the button goes back.</li>
<li>On the <b>Stage</b> tab, click a title (Floor, Camera, Spawn points, Haze...) to fold that part away. It stays folded until you open it again.</li>
<li>Drag the panel's left edge to make it wider; double-click the edge for the default width.</li>
</ul>` },

  { s: "Stage editor: basics", t: "The Layers tab and layer cards", k: "layer card fold unfold menu duplicate delete visible repeat mirror floor setting select layer thumbnail", b: `<p>The <b>Layers</b> tab lists every layer as a card. Click a card to select it (it gets a solid border); click it again to deselect. Selecting is done on the cards, not by clicking in the preview.</p>
<h4>The card's top line</h4>
<ul>
<li><b>▾ / ▸</b> folds or unfolds the card. <b>Fold all</b> at the top of the list does every card.</li>
<li><b>●</b> shows or hides the layer, here and in the game (a hidden layer costs nothing there).</li>
<li>A small picture of the layer (point at it to see it bigger), its depth, and its name (type to rename).</li>
<li><b>⋯</b>: the layer's actions: <b>✎ Edit pixels</b>, <b>⛶ Fill the Hero Clash view</b> (sizes the picture to cover the whole zoomed-out view at its depth), <b>⬇ Download picture</b>, <b>🖼 Replace image…</b>, <b>⧉ Duplicate</b>, <b>Join selected layers (Ctrl+J)</b> and <b>✕ Delete</b> (Undo brings a deleted layer back).</li>
</ul>
<h4>The sections</h4>
<p>Under the value rows the settings are in sections; click a title to open it. The words in blue after a title say what is switched on in it, and a dot means something in it is set.</p>
<ul>
<li><b>Motion &amp; colour</b>: bob, angle, spin, tilt, brightness, scrolling, tint. <b>Keyframes &amp; parent</b>: moving along a path.</li>
<li><b>Placement</b>: repeating, mirroring, <b>Drawn behind fighters</b>, and how the layer sits with the floor.</li>
<li><b>Look, light &amp; shadows</b>: <b>No haze</b>, <b>Additive</b>, <b>Lit by special moves</b>, <b>Normal map (relief)</b> and the fighters' shadows on it.</li>
<li><b>Playing &amp; triggers</b>: <b>Play once</b>, <b>No shake</b>, <b>At the knockdown</b>.</li>
<li><b>Platform &amp; collision boxes</b>: ground, walls, spikes and pits for Hero Clash, and <b>Sticky edges</b>.</li>
<li><b>Loose parts</b>: splits a picture whose pieces don't touch into layers of their own.</li>
</ul>
<h4>The ones you will use most</h4>
<ul>
<li><b>Repeat sideways</b> / <b>Repeat up / down</b>: copies of the picture fill the view, for skies, walls and scrolling pictures.</li>
<li><b>Mirror sideways</b> / <b>Mirror up / down</b>: flips the picture.</li>
<li><b>Floor</b> (layers behind the fighters): how the layer sits with the floor. <b>Auto (by depth)</b> is right for most layers.</li>
</ul>
<p>Can't find one? Type its name in <b>Find a setting</b> at the top of the panel. The other tick boxes are explained in the advanced sections of this guide.</p>
<p>Tip: drag the panel's left edge to make it wider; double-click the edge for the default width.</p>` },

  { s: "Stage editor: basics", t: "Placing a layer: depth, position, size, tilt, opacity", k: "depth x y scale stretch opacity tilt floor angle position size move layer brightness tint", b: `<p>Every layer card has these value rows:</p>
<ul>
<li><b>Depth</b>: below 0 behind the fighters, above 0 in front. Decimals are fine (type them in the box).</li>
<li><b>X</b>: left / right, at the fighters' scale.</li>
<li><b>Y</b>: up / down. For a picture, Y is where its bottom edge sits above the floor line, so Y 0 stands it on the ground.</li>
<li><b>Scale</b>: size. 1 = the picture's pixels as big as the fighters' pixels.</li>
<li><b>Stretch X</b> / <b>Stretch Y</b>: extra width or height on top of Scale.</li>
<li><b>Opacity</b>: 0 invisible, 1 solid.</li>
</ul>
<p>More in <b>Motion &amp; colour</b>:</p>
<ul>
<li><b>Tilt (floor)</b>: leans the picture back like a floor or a slope. It hinges on its top edge; 90 = lying flat, 0 = a standing wall. Good for a river rising to a far bank. Put the layer at the depth of the far edge.</li>
<li><b>Angle</b>: turns the picture around its centre.</li>
<li><b>Brightness</b> darkens it; <b>Tint</b> multiplies a colour into it. Tinting far layers toward the sky's colour makes them look further away.</li>
</ul>
<p>To move a layer with the mouse, select its card, then hold <kbd>Shift</kbd> and drag in the preview. A plain drag pans the camera instead.</p>
<p>If the layer has keyframes, X, Y and Scale move its whole path (or only the key you are editing).</p>` },

  { s: "Stage editor: basics", t: "Changing values quickly: drag, step, reset, arrow keys", k: "drag value scrub shift fine steps reset default nudge arrow keys keyboard plus minus", b: `<p>Every value row has: its name, <b>−</b>, a slider, <b>+</b>, a number box and <b>↺</b>.</p>
<ul>
<li><b>Type</b> an exact value in the number box (click it, type, press <kbd>Enter</kbd>).</li>
<li><b>Drag</b> the value's name or number left / right to change it. Hold <kbd>Shift</kbd> while dragging for fine steps (a tenth as much). <kbd>Shift</kbd> also makes the slider fine.</li>
<li><b>−</b> / <b>+</b> step the value; with <kbd>Shift</kbd> they step 10 times as far.</li>
<li><b>↺</b> puts the value back to its default. It only shows when the value has been changed.</li>
</ul>
<h4>Nudging with the arrow keys</h4>
<p>Select a layer, then press the arrow keys to move it one picture pixel at a time. Hold <kbd>Shift</kbd> to move 10 pixels. With several layers selected, they all move.</p>
<ul>
<li>While you are editing a keyframe (✎), the arrows move that key; otherwise they move the whole layer.</li>
<li>The keys do nothing while you are typing in a box, so click on an empty spot first if they don't respond.</li>
</ul>` },

  { s: "Stage editor: basics", t: "Moving several layers together and joining layers", k: "multi select shift click several layers group move join merge ctrl+j combine pictures", b: `<h4>Selecting several layers</h4>
<ol>
<li>Click a layer's card to select it.</li>
<li><kbd>Shift</kbd>-click other cards to add them. <kbd>Shift</kbd>-click a selected one again to take it out.</li>
</ol>
<p>The first one is the main selection (solid border; its card is the one you edit). The others get a dashed border. A plain click on any card goes back to one selected layer.</p>
<p><kbd>Shift</kbd>+drag in the preview moves every selected layer at once, and so do the arrow keys. Each layer keeps its own depth, so they move together on screen even when they sit at different depths.</p>
<h4>Joining picture layers into one</h4>
<ol>
<li>Select the layers (click one, <kbd>Shift</kbd>-click the others).</li>
<li>Press <kbd>Ctrl</kbd>+<kbd>J</kbd>, or use <b>⋯</b> &gt; <b>Join selected layers (Ctrl+J)</b>.</li>
</ol>
<ul>
<li>The new layer takes every setting of the layer you selected <b>last</b> (depth, scale, motion, name), with one picture holding all of them. The others are removed.</li>
<li>At the normal camera it looks the same as before. When the camera pans, it all moves at the last layer's depth.</li>
<li>Only still picture layers can be joined (not 3D models or animations). The joined picture can be at most 2048 x 2048 pixels.</li>
<li><kbd>Ctrl</kbd>+<kbd>Z</kbd> splits them again.</li>
</ul>` },

  { s: "Stage editor: basics", t: "Finding, duplicating and copying layers", k: "search layer find filter duplicate copy layer import from another stage borrow layers", b: `<h4>Finding a layer</h4>
<p>Type in <b>Find a layer (name or file)</b> above the layer list. Only the layers whose name or file name contains what you typed are shown, with a count such as "3 of 17". <kbd>Esc</kbd> clears it.</p>
<h4>Duplicating a layer</h4>
<p><b>⋯</b> &gt; <b>⧉ Duplicate</b> on any card. The copy appears right below the original, at the same spot: move it with X / Y or <kbd>Shift</kbd>+drag. A picture layer's copy gets its own picture, so painting on one doesn't change the other. The copy keeps everything: animation, keyframes, motion.</p>
<p>Triggers find layers by name. To have a trigger drive the copies too, end the name in the trigger with a * ("Eyes*" matches "Eyes" and "Eyes copy").</p>
<h4>Copying layers from another stage</h4>
<ol>
<li><b>+ Add layer</b> &gt; <b>⇪ From another stage</b>.</li>
<li>Pick the <b>Stage</b> and tick the layers you want (each shows its picture).</li>
<li>Choose whether to <b>Bring the lights fixed to these layers</b> and <b>Bring the triggers that only drive these layers</b>.</li>
<li>Press <b>Import</b>.</li>
</ol>
<p>The copies land right below the selected layer, with their own copies of the pictures and models, so changing them never touches the other stage. If the two stages have a different <b>Stage size</b>, the copies are resized to fit. Use <b>Tint</b> and <b>Brightness</b> to make borrowed art match its new home.</p>` },

  { s: "Stage editor: basics", t: "Loose parts: splitting a layer into pieces", k: "loose parts separate split pieces specks smallest part model parts", b: `<p>A picture often holds several separate things (three crates, two lamps). <b>Loose parts</b> lets you split them onto layers of their own, so you can move, animate or trigger each one by itself.</p>
<ol>
<li>Open the card's <b>Loose parts</b> section. It lists the groups of pixels that don't touch each other, biggest first, with the count in the title.</li>
<li><b>Smallest part</b> hides specks below that many pixels.</li>
<li>Point at a part in the list: it is highlighted in the preview.</li>
<li>Press <b>Separate</b>. The part moves to a new layer right below, in exactly the same place and with the same settings (depth, scale, keyframes, motion).</li>
</ol>
<p>Undo puts it back. Animated layers (frame sheets) can't be split.</p>
<h4>On model layers</h4>
<p>Model cards have <b>Loose parts</b> too: the pieces of the model that don't touch, biggest first. Pointing at one turns it yellow in the view and dims the rest. <b>Separate</b> moves it to its own layer named "&lt;layer&gt; part N", with all the same settings. Models with poses (shape animations) can't be split.</p>
<p>Tip: to fill a gap, separate a part, then <b>⋯</b> &gt; <b>⧉ Duplicate</b> it and move the copy.</p>` },

  { s: "Stage editor: basics", t: "The Stage tab: name, music, background and floor", k: "stage settings name music song background colour floor style perspective flat none floor image tile floor ends built on", b: `<p>The <b>Stage</b> tab holds the settings for the whole stage. (The stage's name is the box in the top bar, next to <b>← All stages</b>.)</p>
<ul>
<li><b>Background</b>: the colour that shows where no layer covers.</li>
<li><b>Music</b>: the song played when this stage is picked and STAGE DEFAULT is chosen on the game's music screen. Choose <b>Built-on stage's music</b>, an MvC2 track, one of your songs from the Music page, or a song from the collection's other games. <b>▶</b> plays it.</li>
<li><b>Plays in</b>, <b>Stage size</b> and <b>Tabs</b>: see "Where a stage shows" and "Making a whole stage bigger or smaller".</li>
</ul>
<h4>The floor</h4>
<ul>
<li><b>Floor</b>: <b>Perspective</b> (a ground running back into the distance), <b>Flat (side view)</b> or <b>None</b> (when a picture layer is the ground).</li>
<li><b>Floor colour</b> and <b>Floor image</b> (<b>Choose image…</b>, <b>✕</b> to remove it), with <b>Floor tile</b> for the size of one tile.</li>
<li><b>Floor ends</b>: the depth where the floor stops, for example just behind your back wall, so the floor doesn't run on to the horizon. 0 = it runs back to the farthest layer.</li>
</ul>
<p>Further down: <b>Camera</b>, <b>Haze (distance)</b>, <b>Fighter shadows</b>, <b>Fighter tint</b>, <b>Ambient sound</b> and <b>Advanced</b> (floor reflection, breaking floor). Those are covered in the Camera article and the lighting and effects sections of this guide.</p>` },

  { s: "Stage editor: basics", t: "Where a stage shows: Tabs and Plays in", k: "plays in arcade never random regular hero clash both tabs custom mvc2 x-men msh xvsf mshvsf mvc punisher danger room test stage selector tab own tabs new tab rename order tab manager tabs.json", b: `<h4>Plays in</h4>
<p>On the <b>Stage</b> tab, <b>Plays in</b> decides in which matches the stage is offered:</p>
<ul>
<li><b>Both</b></li>
<li><b>Regular matches only</b>: every party match that isn't Hero Clash (Versus, Simultaneous, Training).</li>
<li><b>Hero Clash only</b>: for example a stage made for the wide, zoomed-out camera.</li>
</ul>
<p>The game's stage selector only shows the stages offered in that mode, and RANDOM only picks from those. The setting is read when the stage selector opens, so a change shows on the next selector.</p>
<p><b>Also in Arcade</b>, right below, decides if Arcade's random stages may use it too. The text follows <b>Plays in</b>: a stage for Hero Clash only can come up in Arcade's <b>Team Brawl</b> (everybody on screen at once), a stage for regular matches only in Arcade's <b>Tag Team</b>. Untick it and Arcade never picks the stage. Do that for a stage built around stairs, walls or pits, because those only work in Hero Clash. Floating stages never appear in Arcade.</p>
<h4>Tabs</h4>
<p>The <b>Tabs</b> row has a box for each tab of the game's stage selector: <b>MVC2</b> (where the rebuilt MvC2 stages are), then every other tab in use, for example <b>X-MEN</b>, <b>MSH</b>, <b>TEST</b> or tabs you made, then <b>CUSTOM</b> and <b>DANGER ROOM</b> (always the last two). Point at a box to see its full name. Tick every tab the stage should appear under: a stage remade from X-Men: Children of the Atom can sit under X-MEN, or under both X-MEN and CUSTOM. With nothing ticked it shows under CUSTOM.</p>
<p><b>+ New tab</b> at the end of the row makes a tab of your own and puts the stage in it. Tab names are capitals, up to 20 characters (letters, numbers, spaces and a few signs the game's font has).</p>
<h4>Stage selector tabs: make your own</h4>
<p>On the <b>All stages</b> page, <b>Tabs…</b> opens the tab manager. <b>★ FAVORITES</b>, <b>MVC2</b>, <b>CUSTOM</b> and <b>DANGER ROOM</b> are fixed: FAVORITES and MVC2 always come first, CUSTOM and DANGER ROOM always last (DANGER ROOM shows while a stage is in it). Every other tab is just a name that stages use:</p>
<ul>
<li><b>+ New tab</b>: makes an empty tab. It shows in the game once a stage is in it.</li>
<li><b>↑ / ↓</b>: moves a tab left or right on the game's stage selector.</li>
<li><b>Rename…</b>: renames it on every stage in it.</li>
<li><b>Delete…</b>: takes it off every stage. The stages stay; one left with no tab goes to CUSTOM.</li>
</ul>
<p>The order is saved in <code>party_stages\tabs.json</code>. A tab that arrives with an imported stage pack goes at the end (before TEST) until you move it. Group the All stages page by <b>Stage selector tab</b> to see the stages in each.</p>
<p>In the game, <kbd>LB</kbd> / <kbd>RB</kbd> on the stage selector move between the tabs that have stages.</p>
<p>The original built-in MvC2 stages are hidden from the stage selector: their rebuilt copies in the <b>MVC2</b> tab replace them.</p>` },

  { s: "Stage editor: basics", t: "Camera: Max width, Stage width, Stage centre", k: "camera rises with the fighters storeys floors up vertical max width closest view min width zoom in too close stage width stage centre center zoom limit camera pans wide stage cyan box red lines walls hero clash regular camera clamp limit scroll", b: `<p>The <b>Camera</b> part of the <b>Stage</b> tab controls how far the camera can go. In Hero Clash the camera zooms out to fit everyone; in a regular match it scrolls left and right after the fighters and stops at the stage's ends: the red lines when Stage width is wider than Max width, else the edges of the Max width box. Switch the preview to <b>Hero Clash</b> to see the guides: the cyan dashed box is the widest view, the red lines are the stage's ends.</p>
<ul>
<li><b>Max width</b> (640 to 3200 fighter pixels): the widest the Hero Clash camera zooms out. Without a wider Stage width, it is also where the regular camera stops scrolling (centred on the stage's middle; the regular view shows 640 at a time, so 640 = no scrolling). 1920 is the usual widest view. Raise it above 1920 only on a very wide stage: the camera then zooms out further, the fighters get smaller, and the view is taller too, so check the sky and both ends for gaps. Lower it on a small stage (a remade arcade screen) so neither camera shows the picture's edges; the arena walls move in to match.</li>
<li><b>Closest view</b> (1088 to 3200): how close the Hero Clash camera comes when the fighters stand together. 1088 is the usual. Raise it to keep the camera further out, which suits big and floating stages; the same number as Max width keeps the zoom fixed. Regular matches don't use it. Turn on <b>Follow camera</b> and bring the fighters together to see it.</li>
<li><b>Camera rises with the fighters</b>: for stages with several storeys, in Hero Clash. When everyone is on an upper floor, the camera goes up with them. One fighter further down brings it down again, and jumping doesn't move it. It never shows more height than the widest view does, so your art doesn't have to reach higher. If the camera can't reach your top floor, raise <b>Max width</b>. To see it, turn on <b>Follow camera</b> and drag every fighter onto a higher floor.</li>
<li><b>Stage width</b>: how far left and right the camera and fighters can travel. 0 = only inside the widest view. Make it wider than Max width and the camera pans as the fighters move, like the arcade games; the ends are walls. Make sure your pictures reach both ends. When it is wider than Max width, the regular camera stops at these ends too.</li>
<li><b>Stage centre</b>: moves that whole range left (minus) or right (plus). It only matters when Stage width is wider than Max width. The fighters still start in the middle.</li>
</ul>
<p><b>◀ Camera at the left end</b> and <b>Camera at the right end ▶</b> show the preview zoomed all the way out at each end, where the most background shows. Check that nothing runs out there. Then turn on <b>Follow camera</b> and drag the fighters to watch the camera move inside these limits.</p>
<p>If the stage plays in regular matches only, this section is dimmed because it isn't used.</p>` },

  { s: "Stage editor: basics", t: "Making a whole stage bigger or smaller (Stage size)", k: "stage size resize scale whole stage percent bigger smaller", b: `<p><b>Stage size</b> on the <b>Stage</b> tab resizes everything on the stage at once, in percent:</p>
<ul>
<li>every layer's size, place, keyframes and scrolling,</li>
<li>the point lights,</li>
<li>the floor tile,</li>
<li>the triggers' moves,</li>
<li>Max width, Stage width and Stage centre.</li>
</ul>
<p>100 is the size the stage was built at. Type 200 to double it, 50 to halve it, or drag the value.</p>
<p>Use it when a stage looks too small or too big next to the fighters, for example a stage remade from an older game whose fighters were smaller than MvC2's.</p>
<p>When you copy layers from another stage with a different Stage size, the copies are resized to fit this one.</p>` },

  { s: "Stage editor: basics", t: "Trying a stage in a running match (Load in match)", k: "load in match test in game live preview running match force stage", b: `<p>The quickest way to see your stage in the real game:</p>
<ol>
<li>Start a match in the game, on any stage.</li>
<li>In the editor, press <b>▶ Load in match</b> (next to <b>Save</b>). It saves the stage, then puts it into the running match at once.</li>
<li>From then on every <b>Save</b> shows up in that match straight away: move a layer, save, look.</li>
</ol>
<p>In Hero Clash, the stage's Max width and Stage width apply at once too. The stage's card on <b>All stages</b> shows <b>in a match</b> while it is the match's stage.</p>
<p>If nothing happens, check that the game is running and in a fight; the status line under the preview says when it couldn't reach the game. The next match picks its stage on the stage selector as usual.</p>
<p>Triggers can be tried the same way: firing a trigger in the editor also fires it in the game when a match is on that stage.</p>` },

  { s: "Stage editor: basics", t: "Sharing stages as packages", k: "share export import mvc2pkg package send stage friend zip export everything song music wav team preset danger room preset size big damaged cut off", b: `<p>Stages, your own songs, skins, team presets and Danger Room presets are shared as <code>.mvc2pkg</code> package files.</p>
<h4>Exporting</h4>
<ul>
<li><b>One stage:</b> on <b>All stages</b>, the stage card's <b>⋯</b> &gt; <b>Export…</b> saves a package to your downloads. If the stage plays a song you added, the song goes along; songs are big (the size is shown), so you can untick it. A stage without its song plays the music of the MvC2 stage it is built on.</li>
<li><b>A team preset:</b> <b>Export…</b> on the team, on the <b>Presets</b> page.</li>
<li><b>A Danger Room preset:</b> pick it on the <b>Danger Room</b> page and press <b>Export…</b>. Only the preset goes in, not its stages.</li>
<li><b>Everything:</b> <b>Export everything…</b> at the top of All stages makes one package. Tick what goes in: stages, songs, skins, team presets, Danger Room presets. <b>Choose one by one</b> opens the list of a group.</li>
</ul>
<h4>Importing</h4>
<ol>
<li>Press <b>Import package…</b> at the top of All stages (or in the sprite editor's Skins header; <b>Import…</b> on the Presets and Danger Room pages). They all take any package.</li>
<li>Pick the file. The editor shows what is inside.</li>
<li>Tick what you want and press <b>Import ticked items</b>.</li>
</ol>
<p>Nothing of yours is replaced: if a name is already taken, the new one comes in as "… (imported)", and the stages and presets in the package that use it follow the new name. What you already have, exactly the same, is left out.</p>
<p>A damaged or cut-off file is refused, with the reason. If one thing in a package is broken, the rest still comes in.</p>
<h4>What is inside</h4>
<p>A package holds the stage's own files (its pictures, models and sounds) and the songs you added yourself. Music from the game itself is only named, never copied. An older version of the editor still imports the stages and skins of a new package and says it doesn't know the rest. A <code>.mvc2pkg</code> is an ordinary zip file, so any zip tool can open it.</p>` },

  { s: "Stage editor: basics", t: "Depth tips: making a stage feel 3D", k: "depth tips 3d feel haze props foreground parallax contact shadows floor ends flat backdrop", b: `<p>A stage looks like a painted backdrop when everything behind the fighters is equally sharp and nothing stands between them and the back wall. What helps:</p>
<ul>
<li><b>Haze</b> (Stage tab &gt; <b>Haze (distance)</b>): far things fade into a colour, like real air. Take the colour from the sky near the horizon. <b>Amount</b> 0.3-0.6 is a good start; <b>From depth</b> just behind the fighters (about -3); <b>Full at</b> the depth of your farthest scenery. Tick <b>No haze</b> on layers that must keep their colours (the sky itself, a glowing beam).</li>
<li><b>Things at several depths on the ground</b>: a few small props (barrels, crates, a lamp) between the fighters and the back wall, at different depths, with fighter shadows on so they sit on the floor.</li>
<li><b>Something in front</b>: one tall, dark, narrow object nearer than the fighters (depth above 0, such as a post) passing by as the camera moves gives the strongest sense of depth. Keep it narrow so it never hides a fighter for long.</li>
<li><b>Contact shadows</b>: a soft dark patch under props and along the foot of walls and railings.</li>
<li><b>Floor ends</b> (Stage tab): set it just behind your back wall so the floor doesn't run on to the horizon as a flat band.</li>
<li><b>Many layers</b>: from far sky to foreground framing. The best stages have dozens.</li>
<li><b>3D models</b> for big structures the camera should turn around.</li>
</ul>` },

  { s: "Stage editor: basics", t: "Planting things in the ground and planning far layers", k: "plant sword post sign in ground cut at its depth far layers horizon river waterline skyline reflection", b: `<h4>Planting things in the ground (swords, posts, signs)</h4>
<ol>
<li>Give the layer a depth just behind the fighters (-1.5 to -3).</li>
<li>Set its <b>Floor</b> to <b>Over, cut at its depth</b>.</li>
<li>Set <b>Y</b> a few pixels below 0.</li>
</ol>
<p>The part below the ground line is hidden, so it looks pushed into the earth. A grass layer slightly nearer (for example -1.5) hides the join.</p>
<h4>Planning where far layers land</h4>
<p>Far layers don't sit where their Y suggests: because the camera is above the floor, a layer's ground line shows higher the deeper it is. At depth -5 it shows about 26 pixels above the fighters' ground, at -20 about 37, at -30 about 39.</p>
<p>So a river between a near railing and a far city gets only a thin band on screen. To make the water show:</p>
<ul>
<li>Keep the near railing low (waist-high to the fighters).</li>
<li>Lift the far bank (raise its Y).</li>
<li>Put each skyline's reflection at the same depth as the skyline, so it moves with it when the camera pans.</li>
</ul>
<p>Also remember the Hero Clash view: hanging things (signs, lamps) that look right in the regular camera can end up over the horizon when the camera zooms out. Check with <b>Follow camera</b>.</p>` },

  { s: "Stage editor: basics", t: "Smooth motion needs a matching refresh rate", k: "stutter judder jerky scrolling 144hz 120hz 60hz refresh rate g-sync freesync smooth", b: `<p>The game runs at 60 frames a second. On a 144 Hz screen (or 75, 165...), each frame stays up for 2 or 3 refreshes unevenly, which looks like stutter. It shows most on stages with scrolling or swaying layers, and it is not a problem with your stage.</p>
<p>To fix it, do one of these:</p>
<ul>
<li>Set that screen to <b>120 Hz</b> or <b>60 Hz</b> in Windows' display settings.</li>
<li>Play on a 60 Hz screen.</li>
<li>Turn on G-Sync or FreeSync for windowed apps.</li>
</ul>
<p>The game's log file (party.log) has a <code>pacing:</code> line that says which screen the game is on and its refresh rate. Check it before deciding a stage itself is slow.</p>` },

  { s: "Stage editor: basics", t: "Slow stage preview? Turn on graphics acceleration", k: "slow preview low fps lag gpu cpu webgl edge chrome hardware acceleration graphics card", b: `<p>The preview draws 3D models on your graphics card. If the browser has graphics acceleration off, it falls back to the editor's own, much slower drawing, and big stages (like the decoded MvC2 stages) can drop to about 10 frames a second instead of 60.</p>
<h4>How to tell</h4>
<p>The readout at the top of the preview ends in <b>GPU</b>, <b>CPU</b> or <b>CPU (browser has no GPU)</b>. Point at it to see which graphics chip the browser uses.</p>
<h4>Turning it on</h4>
<ul>
<li><b>Edge:</b> open <code>edge://settings/system</code>, turn on <b>Use graphics acceleration when available</b>, then Restart.</li>
<li><b>Chrome:</b> open <code>chrome://settings/system</code>, turn on <b>Use graphics acceleration when available</b>, then Relaunch.</li>
</ul>
<p>Then reload the editor tab (<kbd>Ctrl</kbd>+<kbd>F5</kbd>).</p>
<h4>Still CPU?</h4>
<p>Open <code>edge://gpu</code> or <code>chrome://gpu</code>. If it says WebGL is "Software only" or "Disabled", the browser has blocked the graphics card for itself: update your graphics driver and restart the browser.</p>` },

  { s: "Other stage pages", t: "Other stage pages at a glance", k: "stages menu danger room decoded mvc2 stages overview", b: `<p>Besides the <b>Stage editor</b>, the <b>Stages</b> group in the menu has one more page:</p>
<ul>
<li><b>🛰 Danger Room</b>: picks which stages and songs the <b>Danger Room Simulator</b> switches between, how long each stage stays, platforms, and how fast its hologram changes over.</li>
</ul>
<p>This section also covers the <b>Decoded MvC2 stages</b>: the original stages rebuilt as custom stages you can change.</p>
<p>The Danger Room page needs the game (or the offline editor) running with the mod, like the rest of the editor.</p>` },

  { s: "Other stage pages", t: "Danger Room: choosing its stages", k: "danger room simulator hologram switch every random transition confirm cycle stages playlist", b: `<p>The <b>Danger Room Simulator</b> is a stage that changes: the fight starts on a random stage, and every so often a hologram grid flashes up and the room turns into the next one. The order is random, and every stage plays once before any comes back. In the game, pick it on the stage selector's <b>DANGER ROOM</b> tab (<kbd>LB</kbd> / <kbd>RB</kbd> switch tabs).</p>
<h4>Choosing its stages</h4>
<ol>
<li>Open <b>Stages</b> &gt; <b>Danger Room</b>.</li>
<li>On the <b>Stages</b> tab, click stage cards to tick or untick them (ticked cards have a blue border). The rebuilt MvC2 stages come first, marked MVC2. The tab boxes above the cards switch a whole stage selector tab on or off; <b>Tick all</b> and <b>Untick all</b> do every card.</li>
<li>Choose the options: <b>Floor breaks</b> (Any, Only with floor breaks, None with floor breaks), <b>Favourites only</b>, <b>Time per stage</b> (the stage's own, Random (10 - 30 s), or 15 to 60 s), <b>Platforms</b> (On, Off or Random per stage, for Hero Clash) and <b>Transition</b> (how fast the hologram comes up: Fast, Normal, Slow or Very slow).</li>
<li>On the <b>Music</b> tab, tick the songs it can play (by game), and set <b>Next song</b>: <b>When the song ends</b> or <b>When the stage changes</b>.</li>
<li>Press <b>Confirm</b>.</li>
</ol>
<p><b>More filters (advanced)</b> narrows the stages further: only stages with Hero Clash platforms, stages with or without a <b>void</b> (where a hero can fall to their death), rides (trains, lifts, flights), stages with sounds or events of their own, big or small ones. <b>Order</b> there switches between shuffled and one after the other.</p>
<p>When the room switches to a stage with gaps in the middle of a Hero Clash, nobody falls right away: a <b>hologram floor</b> lies over the gaps for about three seconds. It shifts from blue to red and blinks before it goes out, so get to solid ground. On a floating stage it lifts everyone up to the deck.</p>
<p>Nothing is saved until you press Confirm (the page says "Not saved yet" until then). At least two stages must be in the rotation. The next Danger Room match uses your choice.</p>
<h4>Presets</h4>
<p>A preset is a ready-made set-up you can pick in the game, for example only stages with floor breaks. A few come with the mod. See "Danger Room presets".</p>
<p>In the game, picking the Danger Room opens the same settings on its <b>STAGES</b> and <b>MUSIC</b> screens, where you can change them before <b>START THE DANGER ROOM</b>. The next stage is loaded while the current one plays, so the switch doesn't freeze the game. On the DANGER ROOM tab the stage selector's <kbd>Y</kbd> platforms button is hidden: the <b>Platforms</b> option is used instead.</p>` },

  { s: "Other stage pages", t: "Danger Room presets", k: "danger room preset presets save set-up playlist pick in game custom rename duplicate delete share order hand picked list", b: `<p>A <b>preset</b> is a Danger Room set-up with a name: its stages, options and music. You make and change presets here in the editor; in the game you pick one.</p>
<h4>Making one</h4>
<ol>
<li>Open <b>Stages</b> &gt; <b>Danger Room</b>.</li>
<li>Set the page up the way you want it and press <b>+ Save as preset…</b>. Give it a name.</li>
<li>To change it later, pick it at <b>Set-up</b>, change the page and press <b>Save preset</b>. <b>My own settings</b> goes back to your normal Danger Room settings.</li>
</ol>
<p><b>Rename</b>, <b>Duplicate</b>, <b>Delete</b> and <b>Export…</b> work on the preset you picked. <b>Import…</b> adds presets someone shared.</p>
<h4>Only the stages I ticked</h4>
<p>With <b>New stages join by themselves</b> on, a stage you make or import later is in the preset too, if it passes the filters. Turn it off for a fixed list. With <b>Order</b> (in More filters) on <b>One after the other</b>, the stages come in the order you ticked them: the yellow number on each card.</p>
<h4>In the game</h4>
<ol>
<li>Pick the Danger Room on the stage selector's <b>DANGER ROOM</b> tab.</li>
<li>Go to the <b>PRESET</b> row above START THE DANGER ROOM and press <kbd>A</kbd>.</li>
<li>Pick a preset. The list shows how many stages each one has.</li>
</ol>
<p><b>CUSTOM</b> is your own settings. A preset counts for that match only and never changes your own settings. Stages of a preset that are deleted or switched off are skipped; if none is left, the game tells you to pick another.</p>` },

  { s: "Other stage pages", t: "Decoded MvC2 stages", k: "decoded stages built-in rebuilt airship glacier lava cave river raft original models textures edit mvc2 stage", b: `<p>The <b>decoded</b> stages are MvC2's own stages rebuilt from their original models and textures as normal custom stages. All 17 are there (Airship, Desert, Factory, Carnival, Swamp, Cave, Clock Tower, Glacier, River Raft, Final Stage, Training and their variants). In the stage editor they appear under the original stage names, and they are set to <b>Hero Clash only</b>.</p>
<h4>What you can do with them</h4>
<ul>
<li>Every piece is a 3D model layer you can move, hide, recolour or add to.</li>
<li>Fill the gaps Hero Clash's zoomed-out camera shows with layers of your own.</li>
<li>Use them as a starting point: <b>⋯</b> &gt; <b>Duplicate</b> first to keep the original.</li>
</ul>
<h4>Good to know</h4>
<ul>
<li>Moving parts move like the original on many of them (the airship's rotors, the lava, bats, Glacier's drifting ice, River Raft's canyon). Some newer ones are snapshots where most parts stand still.</li>
<li>Fighter shadows land on a layer only where its shadows option is on. The floors have it on; turn it on for walls yourself.</li>
<li>The Hero Clash fixes come with them: bigger skies that grow as the camera zooms out (in the game only; the preview shows them at normal size).</li>
<li>They are big stages: if the preview is slow, see "Slow stage preview? Turn on graphics acceleration".</li>
</ul>` },
]);
