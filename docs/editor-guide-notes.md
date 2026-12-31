# Editor guide - notes for the public guide

Raw material for TheSplitScreenGuy's planned public guide to the Party Edition editor (started 2026-12-06). Written for
players / stage makers, not for code. Add to it whenever a feature or a how-to comes up.

## 3D model layers: colours

A model gets its colour from two places, multiplied together:

- **Vertex colours** stored in the .obj itself: each vertex line can carry an RGB colour after its position,
  `v 10 -140 10 0.910 0.647 0.141` (0..1). The game and the editor both read them. The generated stages (Skyport's
  crane, airships, beacon...) are coloured this way, with no texture.
- **A colour texture** (the card's Colour button), mapped by the model's uvs. Without one, the vertex colours show as they
  are. With one, vertex colours tint it (white vertices = the texture unchanged).

Then the stage lights shade it (the layer's **Light** value = how much), and **Tint** (Motion & colour) multiplies one
colour over the whole model - the quickest recolour.

## Editing a model in Blender (round trip)

1. **Download** the model with ⬇ on its layer card: a .zip with the .obj, an .mtl and its pictures. Single maps (colour /
   normal / height) have their own ⬇ beside their thumbnails.
2. **Import** in Blender 3.4 or newer: File > Import > Wavefront (.obj) (not "OBJ (legacy)"). Default axes are fine.

### Seeing the vertex colours

Blender imports them as a colour attribute (Object Data tab, green triangle > Color Attributes, usually "Color") but does
not show them by default:

- **Viewport (Solid):** Viewport Shading dropdown (top right of the 3D view) > Color: **Attribute**.
- **Material (Material Preview / Rendered / baking):** Shading workspace, Shift+A > Input > **Color Attribute** (set to
  "Color") > into the Principled BSDF's **Base Color**. The .mtl we write is plain white (Kd 1 1 1), which is why the model
  looks white until then.

### Which part uses which colour / recolouring

- **Read a colour:** Vertex Paint mode (Ctrl+Tab), hover a part, **S** samples it into the brush (shown in the header).
- **Recolour a whole part:** Edit Mode (Tab), Alt+A, hover the part, **L** selects that connected piece (Shift+L adds
  more) > Vertex Paint mode > turn on **face selection masking** (header, cube with a highlighted face) > pick a colour >
  **Shift+K** (Paint > Set Vertex Colors) fills the selection.
- **Paint freely:** Vertex Paint mode, mask off, brush over it.
- **Into a texture instead:** bake the colour attribute to an image (Cycles > Bake > Diffuse, Color only), then use that
  image as the Colour texture.

### Bringing it back

- File > Export > Wavefront (.obj) with **Geometry > Colors** ticked (otherwise the vertex colours are lost). Default axes
  (Forward -Z, Up Y).
- In the editor: 🧊 on the layer, pick the .obj (pick its pictures with it to replace those too; an .mtl picked with them
  decides which picture is which).
- To check after the round trip: if the colours come back darker / lighter than in Blender, it is the colour curve of the
  exported values - report it (an import-side fix is possible).

## Other editor features to cover (2026-12-06)

- **Normal / height maps from colour:** ✨ beside Normal map / Height map on a model card. Bright = raised; the normal map
  asks for a strength (0.5 gentle, 2 normal, 5 strong). The normal map wins when a model has both.
- **Keyframes & parent** (model card): Parent = follow another model (moves / turns with it, keeps where you placed it);
  + Key adds a key (position, rotation, scale; smooth / linear / hold); ✎ edits a key with the preview held at its time;
  Loop = the animation's length in seconds.
- **Timeline** under the preview: play / pause (Space), back to 0, scrub to any moment of the whole stage, speed ¼-2x,
  marks at the models' key times (the selected model's in yellow).
- **3D view** (view tab "3D"): free camera around the stage - picture layers as flat cards at their depth, models in 3D,
  the game camera's view in yellow. Drag = orbit, right-drag / Shift+drag = pan, wheel = zoom, double-click = centre on
  the selected layer.
- **Right panel:** tabs Layers | Stage | Lighting & effects; drag its left edge to resize (double-click: default width).
- **Floor option for models:** "Over, cut at its depth" = only what is above the floor shows (a model sunk into it).
- **Offline editor:** party_editor.exe in the game folder runs the editor without the game (the game must have run once);
  it quits by itself when the last editor tab closes or the game starts.

## Skins: words that must not turn backwards (2026-12-24)

The game mirrors a sprite when the character faces left, so text drawn on a skin reads backwards on one side. On a redrawn
frame: draw the words so they read right with **Face right** on, click **Keep text direction**, drag a box around just the
words (not the bubble's outline), **Box on all redrawn frames** if every frame has them, save. The bubble still changes
sides; the words read right both ways. Up to 8 boxes a frame, redrawn frames only. Advanced mode only.

## Making a stage feel 3D (depth tips, 2026-12-06)

A stage reads as a painted backdrop when everything behind the fighters is equally sharp and nothing stands between
them and the backdrop. What helps:

- **Haze (Stage tab > Haze (distance)):** far things fade into a colour, like real air. Pick the colour from the sky near
  the horizon. **Amount** = how much the farthest layers fade (0.3-0.6 is a good start); **From** = the depth where the
  fade starts (just behind the fighters, e.g. -3); **To** = the depth of full fade (your farthest scenery). Tick **No
  haze** on a layer that must keep its own colours (the sky itself, a glowing beam).
- **Things at several depths on the ground:** a few small props (barrels, crates, a lamp) between the fighters and the
  back wall, at different depths, with **Shadows** on so they sit on the floor instead of floating.
- **Something in front:** one tall, dark object nearer than the fighters (depth above 0, e.g. a post) passing by as the
  camera moves gives the strongest sense of depth. Keep it narrow so it never hides a fighter for long.
- **Contact shadows:** a soft dark patch under props and along the foot of walls / railings.
- **Floor ends (Stage tab, floor row):** where the floor stops, as a depth. Set it just behind your back wall / railing so
  the floor doesn't run on to the horizon as a flat band. 0 = it runs back to the farthest layer.
- Watch the budget: models count against 22000 vertices per frame (two-sided layers count twice). The preview's
  top-right corner shows "models: X / 22,000 vertices" (red when over). Over it, the game skips the nearest models
  (drawn last) - their cards say "Won't show in the game". Hidden layers don't count. Tip: a see-through two-sided
  model only needs its outer surface.
- Models hide each other properly: a model that passes behind another (a train behind a tower) is covered by it,
  whatever their depth numbers, in the preview as in the game. Picture layers don't hide models: a model is drawn over
  every picture layer farther back than its own depth, so keep a moving model's path in front of the pictures it
  should pass behind (or make those buildings models). "Depth test" off on a model opts it out. Only solid models
  (opacity 100%) hide what's behind them; a see-through model (a hologram, a light beam) never covers another model.
- A stage can have up to 256 layers (the game used to stop at 64 and drop the rest without a word).
- The preview remembers each model's picture while nothing about it changes (its place, the view, the lights), so
  still models cost almost nothing per frame; only moving ones (keys, spin, bob) are redrawn.
## Planning where far layers land (river / horizon stages)

Far layers don't sit where their y suggests: a layer's ground (y = 0) shows higher the deeper it is, because the
camera is above the floor. At depth -5 it's about 26 px above the fighters' ground line, at -20 about 37 px, at -30
about 39 px. So a river between a near railing and a far city only gets a thin band on screen. Keep the near railing
low (waist-high to the fighters) and lift the far bank (Neon Harbor puts its waterline about 92 px up) so the water
shows. Put each skyline's reflection at the same depth as the skyline itself, so it moves with it when the camera pans.

## Lights that ride on a moving layer

A point light can follow a layer: on the light, pick the layer as its anchor and set where on the layer it sits
(x / y offset in fighter pixels from the layer's centre, or from a model's pivot). Neon Harbor's hero car carries two:
a pink underglow just under it and a white headlight ahead of its nose, so fighters light up as it passes. Its patrol
drone carries a light 110 px below it, roughly where its spotlight cone meets the ground. Notes:
- The offset doesn't turn with the model: if the car turns round, a "headlight" offset stays on the same side.
- A stage has at most 8 lights (key / point / floor) plus the ambient one.
- To make a light cone look right, draw it as a transparent model (a long cone with a picture that fades along its
  length) parented to the moving model, and anchor a point light where the cone lands.

## Fake rain splashes

Splashes are just an animated picture layer standing on the floor: draw the splash in stages over a few frames (hit,
crown, ring, fade) at many random spots, each spot starting at a different frame, so every frame has splashes at every
stage. Tick "drawn after the floor"; anything drawn below the layer's ground line appears on the floor in front of it.

## A walker crossing the background (Copy gap)

To make something small walk or fly across the stage (a troll, a ship, a bird), crop its animation frames tightly
around it, turn on "Repeat sideways", set "Scroll X" to its speed and "Copy gap" to the empty space you want between
one copy and the next (in the picture's own pixels). Don't put the empty space inside the frames themselves: a
2048-wide frame that is mostly empty costs a huge texture (and four more if Normal map is on) and can slow the game.

## Cheaper relief (Relief lights)

With Normal map on, every light near a picture shapes its relief. "Relief lights" caps that to the strongest few
(0 = all). Set it to 1 on far-back sprites or ones that don't need every light; the look barely changes and the game
does less work.

## Smooth motion needs a matching refresh rate

The game runs at 60 frames a second. On a 144 Hz (or 75, 165...) screen each frame stays up for 2 or 3 refreshes
unevenly, which looks like stutter, most of all on stages with scrolling or swaying layers. Use 120 Hz or 60 Hz for
that screen, play on a 60 Hz screen, or turn on G-Sync / FreeSync for windowed apps. The party.log `pacing:` line
says which screen the game is on and its refresh rate.

## Planting things in the ground (swords, posts, signs)

To make a sprite look stuck in the ground near the fighters: give it a depth just behind them (-1.5 .. -3), tick
"drawn after the floor" and "cut at its depth", and set Y a few pixels below 0. The part below the ground line is
hidden, so it looks pushed into the earth. A grass layer slightly nearer (e.g. -1.5) hides the join.

## Tilting a picture into a floor (Tilt)

A picture layer normally stands up like a wall. "Tilt (floor)" leans it back like a floor or a slope: the picture
hinges on its top edge (which stays at the layer's depth) and the bottom swings toward the camera. 90 = lying flat,
the picture's top as the far edge; values in between give a slope, e.g. a river rising to a far bank. Tips:
- Put the layer at the depth of the far edge: it sorts by that, so everything nearer still draws over it.
- Draw the picture with its far edge at the top. Ripples / tiles drawn evenly will close up in the distance by
  themselves, like the real floor.
- Y still moves the picture's bottom edge (before the tilt): lower it until the near edge sits where you want it.
- Thickness, Normal map and "cut at its depth" are ignored on a tilted layer.
- Neon Harbor's river is a 512 px wide water picture at depth -28, tilted about 78 degrees, its top rows
  transparent (the part beyond the far bank would otherwise show above the waterline).

## Depth goes to -100

Layers can now go as far back as depth -100 (it was -30). Deeper = moves less when the camera pans (a sky or a far
moon at -80 barely moves). A picture keeps its size on screen at any depth, so no rescaling is needed. The floor still
only runs back to -30 unless you set "Floor ends".

## Light depth is only -1 .. 1

A light's "depth" isn't a layer depth: the game reads it as -1 (behind the fighters: stronger rim glow) to 1 (in
front). Bigger numbers are cut to -1 / 1 in the game, and now the editor's preview heroes do the same.

- Saving a stage writes the whole stage as the editor has it loaded. If the stage files were changed outside the editor (by a generator script, or in another editor window), reload the editor page before saving, or the save puts back the old version.

## Stage triggers: things that happen during a round

The **Triggers** tab (next to Lighting & effects) makes the stage change during a fight: the tree catches fire when
the timer runs low, the stage shakes on a KO, lightning now and then...

1. **+ Trigger**, give it a name.
2. Pick **when**: *Timer runs low* (at this % of the time left), *Round start* (seconds after FIGHT), *KO* / *Hyper*
   (the 1st, 2nd... of the round; tick "and every one after" for each one), *After a trigger* (seconds after another
   one), *Now and then* (about every N seconds), *Only by hand*.
3. Add **effects**: a layer (opacity, tint, brightness, size, move), a light (colour, intensity, reach), the haze, the
   sky colour, a shake, a flash. Each has *wait / in / hold / out* in seconds; hold -1 = it stays until the round ends.
4. Press **▶** on the trigger to see it in the preview. If a match is on this stage in the game, it fires there too.
   **▶ Round** plays a whole round fast (timer 99 to 0 in about 30 s) so you can watch the timer triggers in order;
   **Reset** undoes everything.

Tips:
- To make something *appear*, add the layer with opacity 0 (hidden layers cost nothing in the game), then fade it in
  with a trigger.
- A layer name ending in * means every layer starting with that name ("Brazier fire*" = both brazier fires).
- Tick **Additive** on fire, glows, sparks and lightning layers (stage.json "additive": true): they add light instead
  of covering what is behind.
- Tick **No shake** on the ground layers (grass edge, props standing on the floor, front grass) — stage.json
  "noShake": true. The fighters and the floor never shake, so ground layers that do shake look like they slide
  under the fighters' feet. Sky, mountains and other distant layers can keep shaking.
- For things that should happen over the course of a match, use **Fight %** rather than *Timer runs low*:
  matches usually end with the timer only about half down, so timer triggers below ~50% rarely happen.
  Fight % follows the losing team's damage (0 = start, 100 = a team is KO'd), so it always plays out by the end.
  In the editor's ▶ Round the fight reaches 100% when the timer is at half.
- **Fighter shadows** (Stage tab): *Light from* is where the light sits seen from above — 0 in front of the
  fighters (shadows fall back), 90 left, 180 behind them (shadows come towards the camera, e.g. a sunset or a
  burning tree behind the fight), 270 right. *Light height*: low = long shadows. *Darkness*: 0 = none, 1 = usual.
  *Usual light* goes back to the game's normal light. The preview heroes show the shadow as you drag.
- The **Shadows** trigger effect moves that light during a round: a fire can deepen them and make them *flicker*,
  and lightning on one side can flash them the other way (Light from 110 / 250, hold 0.08 s).
- **Fighter tint** (Stage tab): the fighters lean towards a colour (*Amount*) and can be made brighter (*Glow*) —
  a warm sunset, a cold cave. The **Fighters** trigger effect changes it during the round: orange as a fire grows,
  a quick blue-white flash with lightning (Glow ~0.8, hold 0.06 s), a white pop on a KO. The preview heroes show it.
- **Sounds.** *Ambient sound* (Stage tab) loops through the whole match (wind, birds, a crowd). The **Sound** trigger
  effect plays a file once when the effect starts (after *wait*: thunder 0.2 s after the lightning flash), or with
  *Loop* ticked it loops and its volume follows in / hold / out (a fire's crackle fading in). **Choose…** brings in
  any sound file the browser can read (wav, mp3, ogg...) and saves it in the stage's folder as a .wav (60 s at most);
  **▶** next to it plays it. *Volume* is × the game's sound-effect volume (0..2), *Pan* -1 left .. 1 right.
  Loops of the same file share one voice, so a later trigger can turn a loop down or off: Blaze roars at 0.6, then
  Charred sets the same blaze loop to 0 over 10 s. The ambient file counts too (a storm trigger can turn the wind up).
  The preview plays the sounds while triggers run (▶ Round); with the game on this stage, the game plays them instead.
  Keep loops seamless (the end flows into the start) and one-shots short.
- *Needs* lets a trigger wait for another one (lightning only after the fire started).
- **A stage that tells a story (Rimeforge Temple, 2026-12-07):** a frozen hall whose sealed gate hides a forge.
  Fight % 8 the ice groans (white cracks, a small shake) → 22 the cracks glow and the forge shows faintly through
  the ice → 40 the forge wakes (runes glow, the braziers turn from blue to orange, the shadows swing round to come
  towards the camera, the fighters lose their cold tint) → 58 the gate bursts (a *Play once* shard animation with
  *Play from start*, a flash, a big shake, the fighters flash, the shadows flicker) → 6 s later meltwater → 80
  molten. Tricks: the ice picture is half see-through so a hidden layer behind it (the forge) can fade in and show
  through; a layer swap (blue flames fade out while orange ones fade in) changes a fire's colour completely; *Play
  once* layers at opacity 0 + a trigger with *Play from start* and opacity 1 make one-off events (a falling icicle).
  Pictures drawn at 2x and shown at scale 0.5 look sharper in the game.
- Untick *by itself* while making a trigger: it then only fires from the ▶ button.
- Everything goes back at the next round.

## Using Midjourney sprites and sprite sheets
- Midjourney can't make real transparency: ask for a plain flat background (white, grey or dark blue all work) and one subject or a sheet of separate subjects with gaps between them.
- `tools\stagegen\cutsprites.ps1 -In a.png,b.png -Out folder` keys out the background (colour taken from the picture's border) and saves every separate piece as its own PNG (`a_1.png`, `a_2.png`, ...). Pieces that are too close end up merged: re-run with `-Join 3` (smaller gap) or skip them. A dark subject on a dark background (the frozen skeleton) needs a tighter `-Tol 16`.
- Size for the stage's camera: in a 6-player match the game shows only about the middle 570 x 240 px of the "wide view" (x within about +-280 of the centre, from the ground up to about 280 px). Things outside that only show when the camera moves. Hang ceiling pieces just under the wall's top band, and keep front pieces small at the sides: they cover fighters.
- Example: Rimeforge Temple's ice (art in `tools\stagegen\art\rimeforge`, placed by rimeforge.mjs).

## 3D models: things worth knowing
- A model's front faces get little of a key light that shines from above, so a stone model can come out much darker than the same picture. Lower the model's Light (0.5 keeps more of its own colours) or use a lighter texture.
- Models shake with the screen like pictures (since 2026-12-07); tick "No shake" on ground pieces (pillars, braziers) to keep them still.
- A glowing overlay picture lines up exactly with a model's front faces when the faces sit at z 0 and the picture is at the same depth, size and place (Rimeforge's rune glow on its 3D arch).

## Seeing what Hero Clash's moving camera shows (Follow camera)
- In the stage editor's **Hero Clash** view, press **Follow camera**. The view now moves like the game's Hero Clash camera instead of showing the whole arena.
- The two preview fighters stand at the blue anchor on the ground. **Drag anywhere in the view** to move them: the camera pans after their middle, the same smooth way as in a match, and stops at the arena's edges.
- **Drag one of the blue markers** (or use the **mouse wheel**) to spread the fighters apart or bring them together. The camera zooms out to fit them (up to the whole arena, 3x) and slowly back in when they're close (1.7x at the closest).
- The numbers at the top left show the camera's zoom and position, with an arrow while it's still moving.
- Use it to check that props, ceilings and front pieces look right at every zoom: when everyone is close together the game shows far less of the stage than the whole-arena view.
- Shift+drag still moves the selected layer. Press Follow camera again to go back to the whole arena.

## Making a 3D model fly once when a trigger fires
- Give the model layer keyframes and tick **once** (in stage.json: "once": true).
- In a trigger, add a layer effect on it with **play** on, usually with opacity 1 and the model's own opacity 0, so it
  only shows during its run. The keys then start from the moment the effect fires (add a delay to start later) and
  the model stops at its last key.
- Until a trigger plays it, a "once" model sits at its last key, so hide it (opacity 0) or put that last key off-screen.
- Something flying at the camera: animate scale as well as z. A model keeps its on-screen size when only z changes,
  because positions are given as seen from the camera at rest.
- Example: Rimeforge Temple's 'Gate shard' and 'Pyroclastic blast' layers in "The gate shatters".

## Editing a model keyframe: what changed and the keys around it
- While a key is being edited (✎ on its row), every Position / Turn / Scale value that this key changes is yellow: it
  differs from the key before (for the first key, from the key after). Plain = the key leaves that value as it was.
- Under each of those fields: the previous key's value on the left (◀) and the next key's on the right (▶). A value
  in yellow there differs from this key's; grey = the same. "first key" / "last key" when there is none.

## Hanging chains that swing and rattle (parented models)
- Make one model layer per link. Give every link an **id** and set its **Parent** to the link above it. A child follows
  its parent's movement and turns around the parent's pivot, so a sway on the top link carries the whole chain.
- Top link: a slow sway (two keys, roll / pitch a few degrees, Loop 5-6 s). Every other link: a few quick, small,
  uneven keys of its own (roll / pitch about 1-2 degrees, linear, 0.1-0.3 s apart). The small jiggles add up down the
  chain, so the bottom swings the most. That's the rattle.
- Turn every other link 90° (yaw) so they hook into each other like a real chain.
- A key doesn't have to set every value: the ones it leaves out stay at the layer's own value.
- Set **Loop** a little longer than the last key's time, and the animation flows smoothly from the last key back to
  the first.
- Example: Rimeforge Temple's 'Chain (left / right) link N' layers.

## 3D models hiding behind other 3D models
- A fully solid model (opacity 1) hides any model behind it, whatever their order in the layer list. A see-through
  model (opacity below 1) never hides anything.
- **Watch thick or turned pieces.** A model's depth is where its middle sits, and it can reach forward from there. A
  chain link turned 90° is deep enough to poke through the face of a stone arch standing just in front of it.
  Fix: set the model's **Z** a bit negative (it moves back in the world) rather than changing its Depth, which would
  also change the drawing order against the pictures.
- To hide where something hangs from, start it behind a solid model (the chains start under the arch's stones).

## Real alcoves in a flat wall (a picture with holes + a 3D model behind it)
- Make the alcove insides fully see-through (alpha 0) in the wall picture. Then put a 3D model of the curved niche at
  the same depth, listed before the wall, so the wall picture draws over its edges. Statues inside can be 3D models
  too.
- A niche model gets little light from the stage's key light: raise its Light, or use a brighter texture, so the
  inside doesn't go black.
- Example: Rimeforge Temple's 'Wall niche N' and 'Guardian N'.

## Softening a hard edge on the floor (snow, sand, puddles)
- A long strip of loose patches, tick **Repeat** and **Over the floor**, placed at the depth where two floor looks
  meet. It breaks up the straight line (Rimeforge's 'Snow patches (floor)' between the stone and the snow).

## How many 3D models fit
- The game draws at most about **22 000 model vertices** a frame (a triangle = 3 vertices). **Two-sided** models count
  twice. When a frame goes over, the nearest models are left out first.
- Count everything that can be on screen at once, including models a trigger brings in (the shards and ash of the
  gate bursting). Cut the busiest models first: fewer rings / segments on round things, fewer small pieces.

## Things in the game that aren't the stage
- **KO white flash:** for a few frames after a KO the game draws a plain white screen with no stage. That's the game's
  own KO flash, not the stage failing.
- **Hyper backgrounds in Hero Clash:** Game settings → hyper background "No effect" keeps the stage (and its
  animations) running during hyper combos instead of the blue box.

## Effect colours (what glows and what is shaded like the fighter)
- In the game, sprites drawn with **effect colours** glow and light up the stage (fireballs, beams, lightning, sparks).
  Everything else (the fighter, and helpers they call in such as Rush, Servbots, drones or the commandos) gets the
  same shading as the fighter: stage lights, rim light, normal maps.
- Open a character in the **Sprite editor**. The **Effect colours** box under the palette shows the current map.
  Swatches marked with a small star are effect colours.
- **Mark effect colours:** click swatches to switch them between effect and body. Click a palette's number to switch
  the whole row. While marking, clicking a pixel on the sprite switches the colour under it.
- **Show on sprite:** dims everything that is NOT an effect colour, so you can step through frames and check that
  only the effects are bright.
- **Auto-detect:** guesses the map from the character's frames (palettes used mostly by the fighter or a helper with
  dark outlines = body; long thin sprites and outline-free ones = effect). Check the result with Show on sprite.
- **Back to default:** returns to the map that ships with the mod.
- Palette 0 (the fighter's main colours) is always body.
- For the built-in colours, your changes are saved for that character in the game folder (party_fxcolors.json).
  For a **skin**, they are saved with the skin when you save it, so a custom character with its own palettes can
  carry its own map.
- Changes show in the game from the next match.

## Choosing where a stage plays (Regular / Hero Clash / Both)
- Every stage can be limited to regular matches or to Hero Clash, e.g. to hide a stage that looks broken in
  Hero Clash's zoomed-out view.
- **Your custom stages:** Stages page -> pick the stage -> **Stage** tab -> **Plays in**: Both, Regular matches
  only, or Hero Clash only.
- **The MvC2 stages:** Stages page -> the **MvC2 stages: plays in** list under your custom stages (left side);
  pick a setting next to each stage. Saved right away.
- "Regular matches" means every party match that isn't Hero Clash: Versus, Simultaneous and Training.
- The stage selector only shows the stages offered in that mode, and RANDOM only picks from those. If you hide
  every stage for a mode, the selector shows them all anyway.
- The setting is read when the stage selector opens, so a change shows on the next selector.

## Moving surfaces: lava, water (model layers)
- **Wave**: every corner of a model bobs up and down by this many world units. **Wave time** = seconds per bob,
  **Wave spread** = how far out of step neighbouring corners are (30 = bubbling like MvC2's lava, 0 = the whole
  surface rises and falls together). Only visible in the game.
- **Slide texture across / down**: the picture flows over the model (repeats per second; 0.03 = slow lava).
  Pictures on models now repeat when the model's texture coordinates go past the edge.
- Glow layers ("Add" blending) on models: black in the picture means "no glow", so emission maps work as expected.

## Things that happen when someone gets knocked down
- New trigger **Knockdown**: fires when a fighter is knocked down and hits the floor. With "every one after", the number
  is the shortest gap (seconds) before it can fire again (the decoded Cave (Lava) uses 3 for its statue's eyes).
- **Pulse / Pulse time / Pulse start** (model layers): the brightness throbs; give several glow layers different starts
  so they don't throb together.

## Decoded MvC2 stages
- Fighter shadows land on a layer only when its **Shadows** option is on. The decoded stages have it on for their floor layers; turn it on for walls or other layers yourself (Lava Cave has the floor and some rock walls). Glacier's aurora sways like the original (a 12 s loop of shapes that blend into each other, "poseBlend").
- Moving parts move like in the original: the airship's rotors turn, the other airship circles the deck and flies off before the sky clears, Glacier's ice and River Raft's canyon drift past on the game's own course (a 160 s / 80 s loop), Glacier's small floes bob. They are model layers with keyframes ("worldPose": positions in world units); the first scenery layer carries the path and the others follow it as its children.
- A decoded stage (e.g. "Decoded: Cave (Lava)") is the original stage rebuilt from its own models and textures, as a
  normal custom stage: every piece is a 3D model layer you can move, hide, recolour, or add to. Its moving parts
  (lava, bats, splash, glowing cracks, the statue's eyes) are layers with keyframes / Wave / Pulse / triggers.
- Pair it with the original using "Plays in": the original stage for regular matches, the decoded one for Hero Clash
  (where the zoomed-out camera shows the gaps you can now fill with your own layers).
- The preview shows the shapes, textures and glows; the lava's wave, sliding textures, pulsing and the bats' wing
  flaps only show in the game.
- All 17 MvC2 stages now have a decoded version (Airship, Desert, Factory, Carnival, Glacier, River Raft, Final Stage,
  Training and the rest). The newer ones are snapshots: every piece sits where the game draws it, but most moving
  parts stand still (propellers, the river, the aurora), so these are a starting point for your own touches.
- The Hero Clash fixes made to the originals come with them: the bigger skies (Airship, Airship Night, Glacier, Swamps;
  layers named "... sky ..." or "... far (Hero Clash grows)"), the Glacier's darker upper sky and bigger aurora (its
  "Hero Clash aurora size" setting still applies), and the Desert's extra mountains and ground ("... gap fill ...").
  Those sky layers grow as the camera zooms out, in the game only (the preview shows them at normal size).

## Finding and copying layers
- **Find a layer**: type in the box above the layer list - it shows only the layers whose name (or file name) contains
  what you typed, with "3 of 17". Esc clears it.
- **⧉ Duplicate**: on any layer card. The copy appears right below the original, selected, at the same spot - drag it
  (Shift+drag) or use X / Y / Z to move it into a gap. A picture layer's copy has its own picture, so painting on one
  doesn't change the other. A copy keeps everything: animation, keyframes, pulse, wave...
- Triggers find layers by name: to have a trigger drive the copies too, name the effect's layer with a * at the end
  (e.g. "Eyes*" matches "Eyes" and "Eyes copy").

## Layer cards (2026-12-08)
- **+ Add layer** opens a menu: Image layer, Pixel layer or Model layer.
- Each card's **⋯** button holds its actions: edit pixels, fill the view, download, replace, duplicate, delete.
- Click a section's title (Textures, Loose parts, Keyframes & parent, Motion & colour) to open / close it.
- **Textures** (model cards): one row per texture - Colour, Normal map, Height map - each with its picture and
  Add / Replace, ✨ (make it from the colour texture), ⬇ download and ✕ remove.
- **Model scale X / Y / Z**: stretch a model along one of its own axes, on top of Scale (Scale = all three).
- **Loose parts** (model cards): the pieces of the model that don't touch each other, biggest first (up to 60 listed).
  Point at a part in the list to see it: it turns yellow in the view and the rest of the model dims (a part high up
  near the ceiling may only show in the Hero Clash view). **Separate** moves that part to a layer of its own, right
  below, named "<layer> part N", with all the same settings (place, turn, scale, textures, motion) - then move /
  hide / animate it on its own. Undo puts it back. Models with poses (like the bats' wing flaps) can't be split.
  Tip: to fill a gap, separate a part, then ⋯ → Duplicate it and move the copy.

## Music
- **⬇** on every song downloads it: your songs as .wav, MvC2's tracks as .ogg.

## Hit / hurt boxes (Moves page)
- Pick a move, step to a frame (timeline or arrow keys). Drag a box to move it; drag an edge or corner to resize; or type Forward / Up / Width / Height in the step's table.
- + Hurt / + Attack / + Throwable add a box to the step (up to 4 hurt, 2 attack, 2 throwable); ✕ removes one.
- Edits change only the frame shown. Tick "Change every step with this box set" to change every frame that shares those boxes.
- Save boxes: the game uses them from the next match, for every skin of that character. "Game's boxes" puts the original boxes back (then Save).
- Adding an attack box to a frame of a move that doesn't attack may do nothing.

## Music from the other games
- In the music selector, LB / RB switch between games (MvC2, X-Men, MSH, XvSF, MSHvSF, MvC, Punisher, Custom). Each tab has its own Random.
- On the editor's Music page, "Load songs from the other games" lists them per game: ▶ to listen, ⬇ to save a song as an Ogg file, "⬇ All" for a whole game. You don't need to do this to use them in the game.

## Which stage-selector tab a custom stage shows in
On the Stages page, the **Tabs** row (under "Plays in") has a box for each of the collection's games (X-MEN, MSH, XVSF,
MSHVSF, MVC, PUNISHER) and CUSTOM. Tick where the stage should appear: a stage remade from X-Men: Children of the Atom can
sit under X-MEN, or under both X-MEN and CUSTOM. With nothing ticked it shows under CUSTOM. In the game, LB / RB on the
stage selector move between MVC2, the game tabs that have stages, and CUSTOM.

## A layer that is the ground (converted stages)
If a stage's ground is a picture layer (grass, a deck, a street), set that layer's **Floor** dropdown to **Is the floor
(ground picture)**. Layers standing on it (people, props) are then drawn over it whatever their depth, while layers behind
the floor's far edge (sky, far mountains) stay behind it. Set the stage's floor style to None if the picture replaces the
floor completely.

## A picture that walks along a path (keyframes on picture layers)
Picture layers can follow keyframes like 3D models: in stage.json, give the layer "keys": [{"t": seconds, "x", "y",
"scale", "ease": "linear" | "smooth" | "hold"}] and "loop" (seconds). With a frame sheet ("frames" / "ms") whose times add
up to the same loop, the walk animation and the movement stay in step (Samurai Shrine's tray carrier). The keyframe
section on a picture layer's card edits them (x, y and scale), like a model's.

## Small stages: limit how far Hero Clash zooms out
Hero Clash normally zooms out to three times the usual view (1920 fighter pixels wide). On a small stage, such as a
remade arcade screen, that shows the picture's edges. On the Stages page, set **Max width** (640 to 1920) to the widest
view the stage should show; the camera never zooms out further and the arena walls move in to match, so nobody fights
off the picture. Leave it empty for no limit. Psylocke's stage from X-Men: Children of the Atom uses 1280.

## A ride that starts with the fight
A layer's animation and keyframes start when the stage loads, which is before the round. To start a journey (a moving
background) when the fight starts, add a trigger with **When: start**, value 0, and a layer effect with **Play** on each
moving layer. Wolverine's and Psylocke's COTA stages do this.

## Making a whole stage bigger or smaller
On the Stages page, **Stage size** (in %) resizes everything on the stage at once: every layer's size, place, keyframes
and scrolling, the point lights, the floor tile, the triggers' moves and the Max width. 100 is the size it was built at;
type 200 to double it, 50 to halve it. Handy when a stage looks too small or too big next to the fighters. The remade
X-Men: Children of the Atom stages use 200, because that game's fighters were about half the size of MvC2's.

## Copying layers from another stage
**+ Add layer → From another stage** lists your other custom stages. Pick one, tick the layers you want (each shows
its picture) and press Import. The copies land right below the selected layer, with their own copies of the pictures
/ models, so changing them never touches the other stage. If the two stages have a different **Stage size**, the
copies are resized to fit this one. Two options: bring the lights fixed to those layers, and the triggers that only
move those layers. To make borrowed art match its new home, use the layer's **Tint** and **Brightness**.

## The regular camera stops at the stage's ends (2026-12-21)
The Stage tab's camera section is now called **Camera** (it was "Hero Clash camera"), because its limits now apply to
regular matches too. In a regular match the camera (and the fighters) stop at the stage's ends:
- when **Stage width** is wider than Max width: at the red lines (Stage width, moved by Stage centre);
- otherwise: at the edges of the **Max width** box (the cyan box, centred on the stage's middle; the regular view shows
  640 at a time, so 640 = no scrolling);
- no limits set (or Max width 1920 with no wider Stage width): the game's usual limits.

## Letting the camera travel across a wide stage
On the Stages page, **Stage width** (next to Max width) is how far left and right the camera and the fighters can
go in Hero Clash. Leave it empty and the fight stays inside one view (Max width). Make it wider than Max width and
the camera pans as the fighters move, like in the arcade games: the view never zooms out past Max width, but the
group can walk the whole stage, and its ends are walls. The remade X-Men: Children of the Atom stages use a Max width
of one arcade screen and a Stage width of two. Make sure your pictures reach both ends of the Stage width.

## Dragging values
Any value with a slider (Depth, X, Scale, Max width...) can also be changed by dragging: press on its name or its
number and drag left / right. Hold **Shift** while dragging for fine steps (a tenth as much per pixel); Shift works on
the slider too. A plain click on the number still lets you type a value.

## Seeing Max width and Stage width
Both are in the **Camera** section of the Stage tab. Switch the preview to **Hero Clash**: a cyan dashed box shows the widest view the camera allows (Max width), and red
lines mark the stage's ends (Stage width) - the camera pans between them, and the darker area past them is never
seen in a fight. Turn on **Follow camera** and drag the fighters' anchor to watch the camera move inside those limits.

## Trying a stage in a running match
Start a match in the game (any stage), then in the editor press **▶ Load in match** (next to Save): the stage you are
editing replaces the match's stage at once. From then on every save shows up in that match straight away - move a
layer, save, look. In Hero Clash its Max width and Stage width apply at once too. The next match picks its stage on
the stage selector as usual.

## Looking around the whole stage (Free pan)
Press **Free pan** above the preview (Regular or Hero Clash view). Now dragging the view moves it anywhere -
left, right, up, down, with no limits - and the mouse wheel zooms in and out. Handy for big layers that move into
view during the stage's animation: pause the timeline at a moment and look where they are. Double-click the view to
jump back to the game's camera; press Free pan again to turn it off.

## Keyframes on picture layers
Picture layers can move along keyframes too (the converted arcade rides use them). Open a layer's **Keyframes**
section: each key has a time, how it moves on to the next (Smooth / Linear / Hold) and ✎ to edit it - the view holds at
that moment and the layer's X / Y / Scale change that key. Without a key being edited, changing X / Y / Scale moves
the whole path. The yellow marks on the timeline are the selected layer's keys.

## Finding your stages
**Stage editor** opens on an overview of all your stages: a picture of each (its stage-selector thumbnail), grouped
by the stage-selector tab it shows in. Type in **Find a stage** to narrow it down, or change **Group by** (tab, where
it plays, or A-Z). Click a stage to open it in the editor; **← All stages** brings you back. The MvC2 stages'
"plays in" settings are at the bottom of the overview.

## Stage card menu: duplicate, disable, delete
Each stage on the overview has a **⋯** button in its corner:
- **Duplicate** makes a copy of the stage with all its pictures, named "<name> (copy)". Handy to try ideas without
  touching the original.
- **Disable** hides the stage from the game's stage selector without deleting it (the card turns grey and says
  "disabled"). **Re-enable** brings it back.
- **Delete…** removes the stage and its pictures for good (it asks first).

## Nudging a layer with the arrow keys
Select a layer, then press the arrow keys to move it one picture pixel at a time; hold **Shift** for 10 pixels. When
you are editing a keyframe (✎), the arrows move that key; otherwise they move the whole layer. The keys do nothing
while you are typing in a box.

## Preview screen shape
The bar above the stage preview has **Full 4:3** / **Wide 16:9**. Pick the one that matches the game's Display
setting: Full 4:3 is MvC2's own screen, Wide 16:9 is the same picture stretched to fill a wide screen.

## Random palettes
In the sprite editor's colour panel, **🎲 Random palette** gives the character new random colours (each colour group
gets its own new hue, the shading stays). **keep skin** leaves skin tones alone. **🎲 Random FX palette** does the same
for the effect colours only (fireballs, beams, sparks). Press again for another one, Ctrl+Z to go back, and save the
one you like as a skin.

## Hyper combo effects (Game settings)
**Hyper combo effects** and **Hero Clash hyper combo effects** have a tick box for each piece of the hyper combo
background: light beams, far glow, flash streaks, spin flash. Untick a piece to hide it during hyper combos.
## RANDOM COLOURS skin (in game)
At the end of every character's skin list in the game there is **RANDOM COLOURS**: the character in new random
colours (effects, skin tones and outlines stay as they are). Every time you move onto that row you get new ones -
move off and back for another try, then lock the one you like. Game settings > **RANDOM COLOURS skin** turns the row
off.
## Loose parts of a picture layer
Open a picture layer's **Loose parts** section: it lists the separate pieces of the picture (groups of pixels that don't touch), biggest first. **Smallest part** hides specks below that many pixels. Point at a part to see it highlighted in the view; **Separate** moves it to its own layer right below, in exactly the same place and with the same settings (depth, scale, keyframes, motion), so you can move, animate or trigger it on its own. Undo puts it back. Animated (frame sheet) layers can't be split.

## Your own buttons (any player, in game)
Every player can set their own buttons, and they stay with **their controller** (whatever seat it's on next time).
- **Players 3-6:** press **Start** during a fight. The game pauses and your **Buttons** page opens.
- **Anyone:** while the pause menu is open, press **Select** (Back / View) on your controller. On the **Controllers**
  screen, press **Select** too (Select + Start still leaves).
- On the page: **Up / Down** picks a button, **Left / Right** changes what it does (LP, LK, HP, HK, A1, A2 or a
  combination). **Start** saves, **B** cancels, **Y** goes back to the game's own Controller Settings for that seat.
- **Special** and **Hyper** (e178, 2026-12-29): one button does the whole move, for all six players. Hold a direction to pick another
  move. Also taken from the game's own Controller Settings (Special Move / Hyper Combo).

## Lives in Hero Clash
- In Versus (or Training) settings pick Players = Hero Clash, then the **Lives** row (1 to 5 lives).
- Each card in the bottom panel shows diamonds: lit = lives left, dark = lives used.
- A knocked-out hero with lives left comes back after 5 seconds (the card counts down 5, 4, 3...).
- The game ends when only one player has anything left, or at time over: then the most lives + health wins.
- Stage triggers of type **Fight %** count every life: 100% = only one player left.

## Results screen: wins per player
- After every Versus game the results window shows a card for each player (and each CPU fighter) with their wins so far.
- This game's winner gets a gold frame, a crown and "WINNER"; whoever leads has a gold number.
- Rematches keep counting. Starting a new game from the Versus settings starts a new count.

## Sharing stages and skins (packages)
- **One stage:** Stage editor > the stage card's ⋯ > **Export…** saves a `.mvc2pkg` file to your downloads.
- **One skin:** Sprite editor > Skins > the ⇩ on a skin.
- **Everything:** Stage editor > **Export everything…** (all your stages and all your skins in one file).
- **Importing:** **Import package…** (stage editor, or the Skins header) > pick the file > tick what you want > Import.
- Nothing of yours is replaced: if a name is taken the new one comes in as "… (imported)".
- A `.mvc2pkg` is an ordinary zip file, so it can be opened with any zip tool.

## Danger Room Simulator (a stage that changes)
- Pick **Danger Room Simulator** on the stage selector's **DANGER ROOM** tab (LB / RB switch tabs).
- The fight starts on a random stage; every 25 seconds a hologram grid flashes up and the room turns into the next one. The order is random, and every stage plays once before any comes back.
- To choose its stages: in the Party Editor open **Danger Room** (under Stages). Tick the stages you want (MVC2 = a built-in MvC2 stage), how often it switches ("Switch every", or **Random 10-30 s**) and how fast the hologram fades in and out ("Transition"), then press **Confirm**.
- **Switch every: The stage's own** uses the stage's own timing, set right below it: a number of seconds and **Random**. **Between stages** picks a "home" stage that shows between two stages of the rotation (or none). All of it is saved with **Confirm**.
- Leaving the Danger Room page with changes not confirmed asks first.
- (These live in `party_stages\dangerroom.ini` and the `"cycle"` block of `party_stages\custom\danger-room\stage.json`: `"seconds"`, `"random"`, `"home"`, `"fade"`. Any other stage can become a "playlist" stage by giving it a `"cycle"` block by hand.)

## Team Play
- Versus settings: Players **2 vs 2**, **3 vs 3**, **1 vs 2**, **1 vs 3** or **2 vs 3**, Match **Team Play**. Empty seats on the Controllers screen are CPU fighters.
- Everyone is on screen at once, each player controls their own hero, no tagging.
- You can't hurt your teammates. The match ends when a whole team is knocked out (or at time over).
- In Hero Clash Team Play the bottom panel shows team 1 on the left (1P, 3P, 5P, in 1P's colour) and team 2 on the right (in 2P's colour).
- A coloured arrow with the player number floats over every fighter so you can find your teammates. Turn it off in the editor: **Game settings > Team Play arrows**.
- Each player has one life in Team Play.
- **Team colours:** editor Game settings, **Team Play colours**: pick a colour for team 1 and team 2. The arrows over the fighters and the character panels take it at once (also in a match in progress). **Default** goes back to 1P's colour (team 1) / 2P's colour (team 2).

## Installer
- **MvC2PartySetup.exe** can put a **MvC2 Party Editor** shortcut on the desktop (tick the box; on by default). Uninstalling removes it, along with everything else the mod added (see the Steam Deck section below).
- The **Lives** setting only shows when Players is Hero Clash.

## Several animations on one layer (stage editor)
- Open a layer's **Keyframes** section. **Animation** lists **Main** (plays from the stage's start) and the layer's other animations.
- **+ New animation…** makes one with a name; pick it to give it its own keys (**+ Key**, Loop). Pick **Main** to go back. **Rename** / **Delete** are in the same list (renaming also renames it in triggers).
- To start one in a match: a trigger's **Layer** effect, **Animation** = its name. It plays from that moment (with **Play once** it holds its last key).
- Works on picture layers, frame sheets and 3D models. A model's children follow its new animation.
- The file keeps the main animation in "keys" and the others in "anims".

## Sun that turns with a moving stage (stage.json)
- `"shadow": {"follow": "scenery", "sun": [x, y, z]}`: the fighters' shadows come from a sun fixed to that model layer (by its id or name). When the model turns, the sun turns with it. "sun" is the light's direction in the model's own space; leave it out to use the shadow angle / height as they are at the model's start.
- Game settings' shadow follow option still applies: off = still sun, "kept behind" = shadows never fall towards the camera.

## Putting a custom stage under the MvC2 tab
- Stage editor > Stage > **Tabs**: tick **MVC2**. In the game's stage selector it shows in the MvC2 tab after the game's own stages (the grid gets pages when it goes past 18).

## Slow stage preview? Turn on graphics acceleration (Edge especially)
The stage preview draws 3D models on the graphics card (WebGL). If the browser has graphics acceleration off, it falls back to the editor's own JavaScript drawing, and big stages (the decoded MvC2 ones like Glacier) drop to ~10 fps instead of 60.
- How to tell: the readout under the preview ends in **GPU**, **CPU** or **CPU (browser has no GPU)**; hover it to see which graphics chip the browser uses.
- **Edge:** `edge://settings/system` -> turn on **Use graphics acceleration when available** -> Restart. (TheSplitScreenGuy's Edge had it off, 2026-12-10; turning it on fixed it.)
- **Chrome:** `chrome://settings/system` -> **Use graphics acceleration when available** -> Relaunch.
- Still CPU after that: open `edge://gpu` / `chrome://gpu`; "WebGL: Software only / Disabled" means the browser blocked the graphics card for itself - update the graphics driver and restart the browser.
- After changing it, reload the editor tab (Ctrl+F5).

## Advanced settings (model cards and the Stage tab)
Less used settings, mostly there because the converted MvC2 stages need them. They sit in a folded **Advanced** section (a dot after the name = something in it is set). All of them show in the preview as in the game.

**On a 3D model layer's card -> Advanced**
- **World position**: X / Y / Z / Scale are plain world units with no depth correction. The converter sets it on scenery that moves past (Airship, Glacier, River Raft). Turning it on/off moves the model a very long way - leave it as the converter set it.
- **Clock hand**: Off / Minute hand / Hour hand. The model turns like a clock hand at the PC's time: the hand's angle is added to Tilt (minute: 6 degrees a minute, hour: half a degree a minute). Build the hand pointing at 12 with Tilt 0. (Clock Tower.)
- **Shapes** (only models with extra shapes - "poses", more OBJ files with the same vertices, made by the converter): **Shape times (ms)** = how long each shape shows, the model's own first - one number for all or a list like `83, 83, 120` (the last repeats); **Blend between shapes** = each shape slides into the next instead of jumping (Glacier's aurora sway). Without blending they flip like a flipbook (Lava Cave bats, Swamp splashes).
- **Grow when zoomed out** (Hero Clash): while the camera zooms out the model grows by zoom x this (0 = off) about the **Grow from X / Y** point (model units), so a big sky or backdrop never shows its edges in the wide view. **Grow in depth too** also grows it front/back about **Grow from Z**, wider by **Extra width** at full zoom-out. See it in the preview's Hero Clash view.
- **Darken** (with Grow on): as the camera zooms out the model fades towards the colour by height: full at **Darken from height**, gone by **Darken to height** (model units) - Glacier's sky goes dark at the top in the wide view.

**Stage tab -> Advanced**
- **Floor reflection**: tick **Reflect the fighters in the floor** for a wet street / polished ice. **Colour** (light blue = water/ice), **Strength** (at the feet), **Fades over** (fighters' pixels down), **Ripple** (water wobble, 0 = still mirror), **Height** (x the fighter's height; short reads as a floor seen low, as MvC2's camera does). The preview heroes show it.
- **Sun follows a layer**: the light that throws the fighters' shadows turns with a moving model layer (River Raft / Glacier's turning scenery). None = the Fighter shadows settings.

Also new in the preview (2026-12-10): Wave, Pulse and Slide texture (Motion & colour) now move in the preview too, not only in the game.

## The player panel in the Hero Clash preview
In the Hero Clash view the bottom quarter shows an example of the 6-player panel as the game draws it (cards in the player colours with winner portraits, hyper meters, life pips, health). The values are made up - it's there so you can see what the panel covers: keep anything important in the stage above it.

## Camera triggers (Hero Clash)
A trigger can fire when the camera pans past a spot: on the Triggers tab pick **Camera passes**, type the line's x (stage units; negative = left of the middle) and the direction (right / left).
- Tick **and every one after** to fire on each crossing.
- To make two triggers take turns (something moves to whichever side the camera goes, like the Samurai Shrine ninjas), use two lines a little apart (e.g. +150 going right, -150 going left), set each trigger's **takes turns with** to the other, and give the left one **Needs** = the right one if things start on the left.
- Only Hero Clash moves the camera; in other modes these triggers never fire.

### Pulse sharpness (model layers)
Next to Pulse / Pulse time / Pulse start. 1 = a smooth throb. Higher values turn it into a short flash with a longer
dark gap. To make light travel along a model, split it into strips (one layer each) with the same Pulse time and a
Pulse start that steps down a little from strip to strip. Training's grid works this way.

### Effects kit trigger (stops or starts rain, petals, snow...)
In a trigger, add an effect with the target "Effects kit" and an Amount from 0 to 1. The stage's effects kit (rain,
petals, snow and so on) fades to that amount over the effect's In time. Use 0 to stop the rain after a set time, or
start the stage with the kit and fade it back in later. The preview shows the kit and its fades (Regular and Hero Clash views, not the 3D view).
On custom stages the Airship rain no longer stops by itself when the sky clears; use this trigger instead.

### "behind" (stage.json layer flag, 2026-12-12)
A picture layer with a depth above 0 is normally drawn in front of the fighters. Add `"behind": true` to keep it behind
them while it still scrolls faster than they do (a near background, like Hell's fire wall in the converted Marvel Super
Heroes stage). In the editor: **Drawn behind fighters** in the layer card's ticks.

## Moving several layers together (stage editor)
- Click a layer's card to select it, then **Shift-click** other cards to add them (Shift-click a selected one again to
  take it out). The first one is the main selection (solid border, its card is the one you edit); the others have a
  dashed border.
- **Shift+drag** on the view moves every selected layer at once. Each keeps its depth, so they move together on screen
  even when they sit at different depths. The arrow keys nudge them all too (Shift = 10 pixels).
- A plain click (no Shift) on any card goes back to one selected layer.

## Joining picture layers into one (stage editor)
- Select the layers: click one card, **Shift-click** the others. Then press **Ctrl+J** (or a layer's menu: "Join
  selected layers").
- The new layer gets every setting of the layer you selected **last** (depth, scale, stretch, look, motion, name), with
  one picture holding all of them, drawn at that layer's pixel size. The others are removed.
- At the normal camera the result looks the same as before. When the camera pans, the joined layer moves at the last
  layer's depth, and it is drawn in that layer's place among the others.
- Only still picture layers can be joined (not 3D models or animations). The joined picture can be at most 2048 x 2048
  pixels. Ctrl+Z splits them again.

## Stage triggers that pick a random choice ("group" / "pick")
- Make one trigger per choice (for example one per scene), set them to **off** (they never fire by themselves) and give
  them all the same **"group"** name, e.g. `"group": "scene"`.
- Make the trigger that should cause the change (start, knockdown, KO, random, ...) and give it **"pick": "scene"**.
  Each time it fires, one random member of the group fires too, never the one that fired last.
- Example (COTA Danger Room): "Scene roulette" (when: start, pick scene) chooses the first scene when the fight starts;
  "Scene change" (when: knockdown, every, value 5) changes the scene when someone is knocked down, at most every 5 s.
- Each scene trigger fades its own layers in (opacity 1, hold -1) and the other scenes' layers out (opacity 0). Name the
  layers with a prefix ("Jungle: ...") and use a wildcard layer name ("Jungle:*") in the effect.
- On each trigger card: **Group** (type a name; the box suggests the stage's groups) and **Pick one from** (a group).
  A group card says which trigger picks from it, or that nothing does yet.
- **▶ Fire now** fires a trigger in the preview (and in the game when that stage is the one playing). On a picker it
  makes the pick right away, and the status bar says which one it chose; the game is sent that same choice.
## Animated layers that replay pictures in a set order ("order" / "cells")
- An animated picture layer can list which cell of its sheet each frame shows: `"order": [0, 1, 2, 1, 0]`, with
  `"cells"` = how many cells the sheet holds and `"ms"` = each frame's time. A pose that comes back is stored only once
  in the picture, so a long recorded animation (fish swimming for 30 s) stays small. Up to 4096 frames.
- The editor's preview plays these; its frame painter can't edit them (it says so). Made by the COTA converter
  (`cotastage.py --movers`) for recorded moving sprites, and used for Professor X's gesture in the Danger Room.

## Trigger effect "streak" (torn picture)
- A layer effect `"streak": 0..1` draws the layer as thin rows, each shifted and stretched sideways by a random amount
  that changes every 50 ms, some rows left out. 1 = torn apart. Use it with "in" / "out" like opacity, e.g. a scene
  that tears apart while it fades out, and a new one that comes in torn and settles (streak 1 at once, then 0).
- Example: COTA Danger Room's scene change (the arcade's hologram wipe). The editor's preview doesn't show it yet.

## Locked stages (tuned for Party Edition)
- A stage can be **locked** (stage.json `"locked": true`). Its card on All stages shows a **🔒 tuned** badge, and the
  editor's top bar says **Locked: tuned for Party Edition** with an **Unlock…** button.
- Any change to a locked stage (a field, a slider, dragging a layer, a key, saving a painted picture) brings up a popup:
  the stage was tuned for Party Edition and may have engine-specific fixes; changing it may break how it works in the
  game. **Keep locked** puts the stage back as it was; **Unlock and edit** keeps the change (Save writes it, with the unlock).
- **Unlock…** / **Lock again** in the top bar switch it and save at once. An unlocked tuned stage keeps
  `"locked": false`, so the bar stays there to lock it again.
- **Duplicate** gives an unlocked copy to play with. Deleting a locked stage asks twice.
- Selecting layers, playing the preview, switching views and the camera all work while locked.
- Recorded animations can also pack each picture cropped tight ("boxes" + "frameW" / "frameH" in stage.json: each
  cell's place in the sheet and where it sits in the frame), so a small fish doesn't need a manta-sized cell. The
  preview plays them; they can't be painted on or converted. Made by the COTA converter, not by hand.

## Moving the Hero Clash camera's range (Stage centre)
- Stage tab, Hero Clash section: **Stage width** sets how far the camera travels; **Stage centre** moves that whole range
  left (minus) or right (plus). It only does anything when Stage width is wider than Max width (the camera pans).
- **◀ Camera at the left end** / **Camera at the right end ▶** show the preview zoomed all the way out at each end, which is
  where the most of the background shows: check that nothing runs out there.
- Example: The Deep uses Stage width 2170 and Stage centre -242, so the left end shows the whole elevator door, and the
  right end stops before the sea picture behind the window runs out.

## Making fighter shadows bend exactly where your floor meets a wall
- Set the wall layer's **Shadows** to **As a wall**, then **Floor meets it** to **Auto: where its pixels end**.
- The editor reads the wall picture's own pixels: wherever the picture is see-through, the floor (or what is behind)
  shows, and the shadow stays on the floor; where its pixels start, the shadow climbs the wall. This works column by
  column, so a curved or uneven bottom edge is followed exactly (the orange line on the selected layer shows it).
- See-through parts of the wall (windows, gaps) take no shadow at all.
- **At a row** is for a picture whose floor is painted in (not see-through): set the row where the floor meets the wall.
- Tip: if your painted floor looks very deep, fighters' shadows may end on the floor before reaching the wall. A lower
  light (Light height) makes them long enough to climb it.
## Breaking floor (stage Advanced)
Turn on "Breaking floor" to make the ground crack after hard landings and break, dropping the fighters to the next floor.
- Hits: hard landings per break. Breaks: how many breaks (2 breaks = three floors; stage.json "breaks", old name "floors"). Drop: how far each floor is below the last. Lift / Gap / Wait: fall height, time between counted landings, longest wait for lying heroes.
- Name triggers "Floor crack N-h", "Floor break N", "Floor landed N" to add effects; the Fire button on "Floor break N" forces a real break in a test match.
- Each layer has "Floor break move": 1 moves with the floors, 0.5 for a far sky, 0 stays put (crack overlays).
- "Preview floor" shows the stage as it looks after that many breaks.

## Platforms (layer settings)
Tick "Platform" on a picture layer to let fighters stand on it: they jump up through it from below and land on top, crouch on it to drop through, or walk off its end to fall.
- The dotted red line in the preview shows where they stand (every platform layer, always shown).
- "Standing line" (shown when Platform is ticked) moves that line down from the picture's top edge, in the picture's pixels - for a platform drawn with a top face or some depth.
- Keep platforms near the fighters' depth (-1 to +1) and turn Repeat sideways off.
- Platforms only work in Hero Clash matches; in other modes the layer is just a picture.
- Players can switch platforms off for a Hero Clash match: Y on the stage selector (PLATFORMS ON / OFF in its footer). Off = platform layers are not shown and nobody stands on them.
- Breaking floor: "Landings (Hero Clash)" = hard landings per break in Hero Clash (six fighters land far more often; Mojo World uses 6). The crack triggers are spread over these landings.

## Previewing a floor break (2026-12-13)
- Triggers tab: "▶ Fire now" on a "Floor break <n>" trigger plays its effects (flash, shake, sound, hole) and now also drops
  the preview to the next floor, like the fall in the game (~0.65 s); the Preview floor selector (Stage > Advanced >
  Breaking floor) then shows that floor. "Reset" goes back to the top floor.
- Layers a break trigger "plays" (Mutant Hunting's drifting city, its Sentinels) start moving at the same time.
- If the game is in a match on that stage, Fire now breaks the floor in the game too (the real fall).

## Round end triggers (2026-12-13)
Stage > Triggers > a trigger's "when" list > **Round end**. It fires once, the moment the round is decided:
- Versus: a whole team is KO'd (or the timer runs out: the team with less of its health left loses).
- Hero Clash: one hero is left with health / lives.
Pick a character and "wins" / "loses" to fire only when that character is on the winning / losing side
("anyone" + "wins or loses" = every round end). Examples: Genosha (the Sentinel flies off when Sentinel wins,
malfunctions when it loses), The Deep (the shutters close and the elevator goes back up).

## Slower floor-break falls (2026-12-13)
- Falls after a floor break are now slower on every stage: while the heroes fall, their gravity is 0.45x MvC2's own (a fall of about 1 s instead of 0.65 s).
- Per stage: stage.json "floorBreak": {"fallGravity": 0.45}. Smaller is slower (0.25 is about 1.3 s, 1 is the old speed).

### Bob that starts later (bobFrom) and effects under the downed fighter (atLanding)

- `"bobFrom": 22.5` on a layer: no bob until 22.5 s after the layer's animation starts (a "once" layer: after a trigger plays it), then it floats up from rest and back. Used by Ice on the Beach's ride.
- `"atLanding": true` on a layer: when a "knockdown" trigger plays it, the layer moves to the fighter who just went down. Its own x is an offset from that fighter. Fired by hand (editor) it stays at its own x.

### Layer "Floor" setting (2026-12-13)
- **Auto (by depth)** (the default): in a stage with a floor layer, a back layer at or behind the floor's far edge is drawn under the floor; a nearer one counts as standing on the ground and is drawn over it.
- **Behind the floor**: the floor always covers it, whatever its depth (stage.json `"underFloor": true`). Use it for things in the far scenery, like boats or dolphins out at sea behind the ice.
- **Over the floor / Over, cut at its depth**: unchanged.

## Trigger "only near" (2026-12-13)
- Hyper and Knockdown triggers can fire only near a spot: tick "only near", then x (stage units, - = left) and ± (how
  close). Hyper: fires when any fighter is that close while a hyper runs (once per hyper). Knockdown: when the fighter
  who went down is that close. Type a layer name to follow a moving layer (a walking figure): x is then added to its place.

## Named palettes (ready-made skins)

The installer option **Named palettes** adds about 30 colour schemes per character (Midnight Navy, Jade Temple,
Cherry Blossom...). On the select screen they come after your own skins in the colour list. In the editor's Sprite
editor they are in the **Named palettes** box under Skins: click one to load its colours, then change what you like and
**Save** to make it one of your own skins (the named one stays as it was). They never count toward your 30 own skins.

- **Song banner (Game settings):** when a fight's song starts, a 'NOW PLAYING' panel with the song's name slides in on the left for a few seconds, and again each time the Danger Room changes song. Untick 'Song banner' to turn it off. In the Danger Room a new random song starts whenever one ends, unless you chose one particular song.

## Danger Room settings (2026-12-17)
- **In the game:** pick the Danger Room Simulator on the stage selector. Instead of the music list you get the Danger Room screens. **STAGES** has floor breaks (any / only / none), favourites only and time per stage, then one check box per stage tab. Press RIGHT on a tab to tick single stages. **MUSIC** (LB / RB or an assist button) has one check box per game, and RIGHT on a game lists its songs. A switches things on and off. Y, or A on START THE DANGER ROOM, starts. B goes back to the stage selector.
- **Saved for next time:** every change is kept (party_stages\dangerroom.ini), so the next Danger Room starts with the same stages and songs. The cursor opens on START, so one press plays it the same way again.
- **In the editor:** Stages -> Danger Room has the same settings. The **Stages** tab has the floor-break, favourites and time options, tab check boxes and stage cards; a card's orange label says why a ticked stage is left out right now. The **Music** tab has games with their songs (click a game's name to hide its list). Confirm saves; the counts at the bottom show how many stages and songs are in.
- **Song banner position:** regular matches show it bottom left, above the power bar; Hero Clash shows it top left.

## Installing on the Steam Deck (or any Linux PC) (2026-12-17)
There is a second installer for the Deck: **MvC2PartySetup-SteamDeck** (one file, about 716 MB, the same content as the Windows installer). No PC needed.
1. Switch the Deck to **Desktop Mode**. Copy the file to the Deck (for example into Downloads).
2. Make it runnable: in Dolphin right-click it > Properties > Permissions > tick **Is executable**. Or in Konsole: `chmod +x ~/Downloads/MvC2PartySetup-SteamDeck`
3. Double-click it. It opens the same setup window as on Windows: tick the stage sets you want (the arrow on a card lists its stages), then press **Install**. A progress bar shows how far it is, and at the end a panel shows the Steam launch option to type.
4. It finds the game through Steam (also on the SD card). If it can't, press **Browse...** and pick the game folder (or click the folder box and type it).
5. Text menu instead (Konsole): `~/Downloads/MvC2PartySetup-SteamDeck --text`. Type a number to switch an option on or off, **L2** lists the stages of option 2, **I** installs, **U** uninstalls, **Q** quits. It's also used by itself when no window can open.
6. **Two steps in Steam (once):** right-click MARVEL vs. CAPCOM Fighting Collection > Properties. Under Compatibility, force Proton Experimental (regular Proton mixed up controllers). Under General > Launch Options, enter exactly: `WINEDLLOVERRIDES="xinput1_3=n,b;dinput8=n,b" %command%` (until 2026-12-29 this said only dinput8: the mod then didn't load for players.) The installer reminds you at the end. It never changes Steam's settings itself.
- Same rules as on Windows: installing keeps your own stages, skins, presets, music and party.ini; stages you already have are only replaced when you turn on "Replace stages I already have" (old copies go to party_stages/replaced/<date>).
- **Uninstall removes everything the mod added**, on Windows and the Deck: the mod itself, all the stages, music, skins, presets and settings (every party_* folder and file, party.ini), the log, and the editor shortcut, and it puts the game's own menu back. Your own stages and skins go too, so copy any you want to keep first (for example with the editor's share export). It asks before it starts and can't be undone.
- Editing on the Deck: use the in-game editor (**F11**). The offline Party Editor (party_editor.exe) is Windows-only, so the Deck installer makes no shortcut.
- Without the menu: `MvC2PartySetup-SteamDeck --install` (or `--uninstall`), optionally followed by the game folder and options such as `--nopalettes` or `--replace`. `--help` lists them. The log is /tmp/MvC2PartySetup.log.
- The SD card needs room: the full install takes up to about 1.2 GB. The menu warns when there isn't enough.

## Favourite songs (2026-12-19)
- **In the game:** on the music selector (after the stage) press **X** on a song to star it, X again to take the star off. Starred songs get a gold star, and the **★ FAVORITES** tab (the first tab, LB / RB) lists them in the order you starred them, with **RANDOM (FAVORITES)** to play one of them at random.
- **In the editor:** Music page: the ☆ button at the start of each song row stars it (★ = starred) - your own songs, the MvC2 tracks and the other games' songs. **Favourites only** at the top shows just the starred ones. Stars are shared with the game (party_music\favorites.ini).
- **Danger Room:** the MUSIC page has **FAVOURITE SONGS ONLY** (in the editor: Stages -> Danger Room -> Music -> "Favourite songs only"), so the room only plays songs you starred.

## Controller names (2026-12-19)
- The **Controllers** screen now shows each pad's real name (for example "Xbox Series X|S Controller", "DualSense", "8BitDo Controller") instead of the same "Controller (Xbox 360 Controller for Windows)" for every pad. Two pads of the same kind show as "... 2" for the second one.
- On the **Steam Deck** (or with Steam Input on), Steam hides the real pads behind its own virtual ones: they show as "Steam pad 1", "Steam pad 2"... (Steam pad 1 is usually the Deck's own controls). Turning Steam Input off for the game shows the real names.

## Skins on Colossus and Shuma-Gorath (2026-12-19)
- Their skins (and named palettes) now hold their colours through the game's palette animations: Colossus' metal shine and armour glow, and Shuma-Gorath's body fade, play in the skin's own colours instead of flipping back to the game's. Tick **Steady colours** on a skin to drop those animations altogether.

## Arcade with friends (2026-12-19)
- **Start it:** Select Game -> Party Edition -> **Arcade** (the menu reads Versus, Arcade, Training; the cursor starts on Versus). The **Arcade Settings** list opens:
  - **Players** - 1, 2 or 3 players on one team. With fewer players than heroes, in Tag Team player 1 also runs the extra heroes; in Team Brawl the CPU fights as your extra heroes, and the team leader picks them.
  - **Heroes** - how many heroes your team takes in: **1 Hero**, **2 Heroes** or **3 Heroes** (default), always against the CPU's 3. Never fewer than the players (3 players = 3 heroes). Two players can play 2 heroes with no extra hero; one player with 1 hero is a challenge run. Your team is out when all its heroes are down.
  - **Match** - **Tag Team** (the classic arcade: one hero on screen, tag partners in) or **Team Brawl** (all your heroes fight the CPU's three at once, like Team Play). The last boss, Abyss, always comes one form at a time.
  - **Assist Calls** - **On-screen Player** (the player on screen calls every assist) or **Each Player** (teammates call their own assist: A = alpha, B = beta, Y = gamma on the default buttons, which are LK / HK / HP). Only for Tag Team with 2 or 3 players.
  - **Stages** - **Random Stages** (every match on a random stage) or **Arcade Order** (the arcade's own stages, but the rebuilt MvC2 versions from the MVC2 tab). The final stage is always the game's own.
  - **Stage Pool** (Random Stages only) - **MvC2 Stages** (the MVC2 tab), **All Stages** (MvC2, the other games' and custom stages) or **Favorites** (the stages you starred in the stage selector; with none starred it uses MvC2 Stages). Danger Room, test stages and Training are never picked. Stages set not to play in a mode (Plays in) are skipped.
- **Controllers:** move up to that many pads onto **Team 1**. Team 2 is the arcade's CPU team: nobody can join there, and no pad can join mid-game as a challenger.
- **Character select:** each player picks their own hero; you only pick as many heroes as the Heroes setting says. The presets panel (LB) has the team tab and the 1-hero tab (no whole line-up tab: in Arcade the team is the whole line-up). The same hero can be on your team up to 3 times; each copy gets its own colour (a colour a teammate already has with that hero can't be chosen again, and the second copy starts on the next colour). Abyss forms can't be picked in Arcade (a preset with one gets a random hero in its place).
- Your choices are remembered for next time.
- **Platforms:** Arcade stages are played without Hero Clash platforms, whatever the stage's own setting.
- **After a loss:** press Start on the continue screen to go back to the Party Edition select with the same players and settings.

## Small changes (2026-12-19)
- **Screens (Simultaneous on 2 monitors):** the Screens row only shows when the PC has two or more monitors (never on the Steam Deck). Your saved choice is kept and comes back when a second monitor is plugged in.
- **Stage selector:** the custom stages are read in the background when the game starts, so the selector is complete when it opens.
- **Danger Room page (editor):** the stage pictures follow the **Platforms** setting (with / without platforms; Random shows the stage's normal picture).

## Editor quality-of-life additions (2026-12-19)
**Stage editor**
- **Keys on the layer list:** Delete / Backspace deletes the selected layers (one question, naming triggers, lights or child models that use them; Undo brings them back), Ctrl+D duplicates them, Ctrl+A selects every layer the list shows, Esc clears the selection. Ctrl+S saves the page you are on (stage, skin, boxes, Danger Room).
- **Layer list filters:** next to the search: **Show** (pictures, pixel layers, models, platforms, animated, hidden, in front, behind, used by triggers) and **Order** (stage order, depth, name). With several layers selected a bar shows: Duplicate, Hide, Show, Depth - / +, Scale - / +, No shake, Delete.
- **↕ New depth, same look…** (a picture card's ⋯ menu): give a layer another depth while it keeps its size and place on screen. x, y, scale and keyframes are worked out again (the old hand math for slipping a front splash behind the floor).
- **🗂 From the stage folder** (+ Add layer menu, and "Replace from the stage folder…" in a card's ⋯ menu): use a picture already in the stage's folder; the layer gets its own copy.
- **⟳ Reload pictures** (top bar): reads every picture and model again from the folder after you changed one in another program or a script. Unsaved changes stay.
- **Lights:** ↑ / ↓ move a light (trigger effects follow it), ⧉ duplicates, 📋 copies it to paste on any stage (**Paste light** next to + Add). Removing a light says how many trigger effects use it and fixes their numbers.
- **Triggers:** a search box, Fold all, ⧉ duplicate, 📋 copy and **Paste** (also between stages), ⧉ on each effect. A trigger pointing at a missing layer, light or trigger gets a red border and a line saying what is wrong.
- **Keyframes:** ⧉ on each key, **Copy keys** / **Paste keys** between layers, **Shift times…**.
- **Floor breaks:** the floor to preview is also in the view bar (on stages with a breaking floor).
- **Packed sheet** chip on a card: the picture is a converter's packed sheet (cells in an order); replacing it with a differently laid-out picture breaks it.
- The preview heroes and their colours are remembered. A layer at depth exactly 0 shows in the preview (it was missing). Tilted floors are drawn smoother. Pausing the timeline also holds animations a trigger started.
- Leaving a stage with changes asks once: **Save / Don't save / Stay here**. Undo steps are kept when you go back to a stage (while the editor stays open).
- Opening a stage no longer rewrites its stage-selector picture (only Save does, or a stage that has none).

**All stages**
- **Sort** (A-Z, recently changed, most layers) and **Show** (locked, not locked, disabled, Hero Clash only, Regular only). Enter in the search opens the first stage found; Tab + Enter opens a card.
- Card ⋯ menu: **Rename…**, **Tabs…**, **Lock / Unlock**. Duplicate opens the copy.
- **+ New stage** asks the name, the stage it is built on, where it plays and its tab in one window.
- **Deleted…** (with an updated editor server): deleted stages and skins go to a bin (`party_stages\_trash`, `party_palettes\_trash`) and can be brought back, or the bin emptied.
- **Backup…** saves one zip of everything you made (skins with their sounds, art and box edits, presets, music, game settings, stage lights, effect colours, Danger Room choices; custom stages if you pick "With custom stages"). **Restore backup…** puts one back: every file it replaces is kept first in `party_backup_before_restore\<date-time>`. Game settings, stage lights and effect colours apply at the next game start. (Updated editor server only.)

**Other pages**
- **Skins:** find, sort (oldest / newest / A-Z), ✎ rename and ⧉ duplicate on each skin (its sounds and art follow; presets are fixed; needs the updated editor server), **⬇ All** exports every skin of the character as one package. Switching skin or character with unsaved changes asks first.
- **Moves:** Ctrl+Z / Ctrl+Y undo and redo box edits.
- **Sounds:** find (number or name), **Only replaced**, **Copy from skin…** (another skin's replacements into this one). Waveforms load as you scroll.
- **Presets:** find, ⧉ duplicate, **Copy to…** another team size. A preset the game added while the page was open is kept when you save (updated editor server).
- **Music:** find, total size, drop songs on the page, **⬇ All** as one zip.
- **Danger Room:** a search in the stage grid. Fixed: the page now shows the choices you saved before (time per stage, stages and songs left out, favourites). Before, it showed the defaults, and pressing Confirm reset them.
- **Offline editor:** if port 8765 is taken it uses the next free one (8766-8775). `party_editor.exe --keep` keeps it running after the last editor tab closes.
- **Game settings:** **Find a setting**, ↺ on each changed row (back to the default), **Reset all…**.
- **Guide:** **⇥ Beside** keeps it open next to the editor; **F1** opens the article for the page you are on.
- The address shows the page and character (`#stages/13`): Back / Forward and bookmarks work.
- Errors show red and stay until clicked. Labels and skin art ask before they are deleted.
## The Party Edition tile in the Select Game menu (your own picture)
- The tile picture is one file: `src\installer\art\party_tile.png`.
  - Size: 512 x 512 pixels (other sizes are scaled to that).
  - Format: PNG, RGBA. Transparent pixels show the menu behind the tile.
- The file that ships now is a plain placeholder: a purple square with "PARTY EDITION" on it.
- To use your own art: replace the file, then build the installer again (`src\tools\makeinstaller.ps1`). The build turns it into the game's texture format (BC7, 9 mips) and puts it in the menu patch.
- Use only art you own: it ships in the installer.

## Game settings: Advanced / performance (2026-12-20)
Four ways of drawing that mostly matter for speed on the Steam Deck. Leave them on Automatic: the PC gets the safe ones (no fighter after-image), the Steam Deck the fast ones. Change one only to compare: "Don't wait for the graphics chip each frame" is the big one on the Deck (60 fps without a fixed GPU clock). If fighters show a faint ghost on PC with shaders on, check that "Keep the fighter-light mask on between draws" is off. Saved in party.ini [debug]; the game picks a change up within 10 seconds.

## Start a match on a lower floor (2026-12-21)

- On the stage selector, pick a stage with floor breaks (Steelrise, Squarewood Dig, ...). A panel opens with one picture per floor.
- Left / Right picks the floor, A starts the match there, B goes back to the stages. The choice isn't remembered: the next time the panel starts on floor 1.
- The skipped floors are passed at once: no fall, no debris or sounds, but their lasting changes (a hole in the road, new railings, other lights) are already there. The breaks below still work.
- The Danger Room has its own START FLOOR row (Floor 1 / Random floor).
- In Hero Clash, Y in the panel turns the platforms on / off (as on the selector); the floor pictures follow.
- Stage makers: the editor saves the floor pictures (thumb_floor2.png, thumb_floor3.png, ..., and with platforms also thumb_floor2_plat.png / thumb_floor2_noplat.png) with the stage's other selector pictures, drawn with the "Preview floor" view and the floors above's crack / break / landing triggers already done (so the Rocky Mountains' rapids and Gravenholt Manor's library and crypt show). The installer draws the same pictures for the stages it rebuilds.

## Fireball (2026-12-23, in the guide)
View bar > Fireball: drag it over the preview to see special-move light. A dark box = a pasted piece without "Lit by special moves".

- 2026-12-23: **Preview heroes** is one button now (a small window: up to six heroes, character + skin each, Reset positions). In Hero Clash + Follow camera each hero is dragged sideways or up. **Max width** goes to 3200. Guide text updated; the guide's screenshots of the view bar still show the old four dropdowns.

## Example stages and "Open example" (2026-12-24, in the guide)
- `src\tools\guide\examples.json` is the one list: id, name, `at` (which editor buttons offer it: layers, keys, trig, fx, lights, haze, shadow, sound, camera, sun, floor, adv), `articles` (guide titles that show it), look, how, note.
- `build-guide.ps1` puts it into the editor as GUIDE_EXAMPLES. Articles get their example box by themselves; in the text, `<a data-example="walker-test">...</a>` opens one; `<div data-examples></div>` = the whole list.
- In the editor, `data-ex-at="layers"` on a button offers that place's examples. A stage that isn't installed gives a plain message.
- Never edit the guide part of index.html by hand. It had drifted from the sources (docked guide, F1, fireball, Camera article); they were synced back on 2026-12-24. A hand edit there is lost at the next build.

## Danger Room presets and share packages (2026-12-25, in the guide)
- **Make a preset:** Stages > Danger Room, set the page up, **+ Save as preset...**, give it a name. Later: pick it at **Set-up**, change the page, **Save preset**. "My own settings" = the normal settings.
- **Fixed list:** turn off **New stages join by themselves**. More filters > Order > One after the other plays them in the order you ticked them (yellow numbers).
- **In the game:** Danger Room screen > **PRESET** row (above START) > A > pick one. For that match only; your own settings stay. Presets can't be made or changed in the game.
- **Share:** Export... on a stage (its song can go along), a team (Presets page), a Danger Room preset, a skin; or **Export everything...** with a tick list. Songs are big: the size is shown.
- **Import:** any Import button takes any package. It shows what is inside first. Nothing is replaced: a taken name comes in as "... (imported)"; what you already have is left out.

## Films on a stage (prototype, 2026-12-25; NOT in the guide yet: the editor has no buttons for it)
- A layer can play a video: put `name.avi` in the stage's folder and add `"video": "name.avi"` to the layer in stage.json. Keep its picture: it shows when the film can't play.
- The file must be a Motion-JPEG .avi (command in docs\stage-maker.md section 35). It has no sound in the game, stops with the pause menu and loops by itself.
- Write the guide article once the editor has a "Film" button on the layer card.

## Collision boxes: solid floors, walls and ceilings (2026-12-26)
- Stage editor, a layer's card, **Collision boxes**. *Edit on the preview*: drag on the preview to draw a box, drag it to move it, drag an edge or corner to resize it, Delete removes the picked one, Esc or *Done* ends. Shift+drag still moves the layer. *+ Whole picture* puts one box around the picture; X / Y / W / H are in stage units (Y 0 = the floor).
- Solid from every side: fighters stand on top, can't walk through the sides, hit their head on the bottom. The user's rule (2026-12-26): a **Platform** is jumped up through, landed on, and left with a double tap down; a **collision box** blocks the jump from below, is reached only from its left or right, and double tap down does nothing.
- Ramps: drag the round yellow handle beside the picked box (or type *Tilt* in degrees) to tilt it. Fighters walk up and down slopes to 50 degrees; steeper ones block like a wall.
- Stairs: one box per step, each at most 24 high and at least 40 wide: fighters walk up and down them. A higher step has to be jumped.
- Hero Clash only. The boxes stay where the layer is placed; they don't follow its animation.
- *Boxes start off* + a trigger's layer effect *Solid: on / off* = a gate that opens or closes.
- Open "Example: Collision boxes" in the TEST tab to see a wall, a tower, stairs, a ceiling and a gate.

## Spawn points (2026-12-26)
- Stage editor, Stage tab, **Spawn points**: *Set spawn points* makes six markers at the usual places; drag them on the preview. No marker belongs to a player: starts are random (2026-12-26). They settle on the box, ramp or floor under them. Red = it touches a box, the game moves that hero beside it.
- *+ Point* adds more places to start and to come back with a new life (a random one away from the others).
- *Boxes: on* above the preview also shows or hides the markers. Hero Clash only.

## Kill boxes, hurt boxes, floating stages (2026-12-26)
- A layer's *Collision boxes* section: *+ Kill box* (red) and *+ Hurt box* (pink), or change a box's kind in its row: Solid, Kill, Hurt. A hurt box has a damage % and a knockback (light, normal, strong).
- Kill box below the floor = a pit. Lava or spikes on the floor work too.
- Stage tab, Floor, *No floor (floating stage)*: heroes only stand on platforms and collision boxes; falling off is a K.O. It sets the stage to Hero Clash only.

## Sticky edges (2026-12-26)
- Tick box *Sticky edges (can't walk off)* in a layer's *Platform & collision boxes* section: nobody walks, dashes or gets pushed off its platform, boxes, or the floor beside its pit. Jumping, hits and throws still take a hero off; double tap down still drops through a platform. White posts mark such edges in the preview.

## Stage editor layout (2026-12-26)
- *Find a setting* on top of the right panel: type a name, pick it, the panel opens at it.
- Layer cards: the tick boxes are in sections (Placement; Look, light & shadows; Playing & triggers; Platform & collision boxes). Blue words after a title = what is on. The round button on the card's top line shows / hides the layer (was the *Visible* tick box).
- Stage tab: Stage, Floor, Camera, Spawn points, Haze... each fold on a click, remembered. *No floor* moved to Floor.
- The preview fills the space; its bottom right corner drags it bigger / smaller in the same shape (double-click = as big as fits). *Full screen* at the right end of the top bar.

## Jin's Blodia hypers: hold down (2026-12-27, in the guide)
- Hero Clash + Team Brawl. Normal = near Jin (one regular screen wide, dense). Down held within ~0.6 s of the flash = from the screen's edge (most of a wide screen, spread out). Same damage per shell and same length. CPU: always normal.

## Controls page and Steam Deck (2026-12-29, in the guide)
- *Controls* (left menu): six players, ten buttons each, saved at once. *Apply a preset*, *Save as preset…*, *Copy to all*, *Use the game's settings*. Top row: one preset for all six players. Bottom: rename / delete presets.
- Small screens: smaller side panels; *Edit pixels* hides the frames and animation list. Touch: bigger targets, two fingers move the sprite view, *Hold Shift* button.
- Deck: start the game in Desktop Mode, open http://127.0.0.1:8765 in a browser.

## Ratio (uneven Tag Team and Team Play matches, 2026-12-29)
- Versus / Training Settings, last row, only for 1 vs 2, 1 vs 3, 2 vs 3 with Match = Tag Team or Team Play: **Off** (default) or **Auto**.
- Auto: the smaller team's health is worth more: 1 vs 3 x3, 1 vs 2 x2, 2 vs 3 x1.5. The bar goes down more slowly; a HEALTH x3 tag shows under it (Team Play: X3 on the cards).
- Time over compares health with the ratio counted in.

## Presets page: Boss Clash (2026-12-30)
- Two more list buttons: "Boss Clash - Boss" (one hero with skin, size, damage, meter gain, blocking) and "Boss Clash - Challengers" with a number (1 to 5). Copy to... and Export... work for both.
