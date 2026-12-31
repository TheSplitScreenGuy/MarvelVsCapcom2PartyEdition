GUIDE_PARTS.push(...[
  { s: "Stage editor: advanced", t: "Advanced stage making: an overview", k: "overview advanced lighting effects triggers models keyframes floor break platforms what can I do", b: `<p>Once your layers are in place, the stage editor can do a lot more than show still pictures. This part of the guide covers the tools that make a stage feel alive:</p>
<ul>
<li><b>Lighting &amp; effects</b> tab: lamps, sunlight, glowing lava light from below, and moving weather such as rain, snow and cherry blossoms.</li>
<li><b>Haze</b> and <b>Fighter shadows</b> (Stage tab): depth in the air, and where the fighters' shadows fall and climb up walls.</li>
<li><b>3D model layers</b>: real 3D objects with textures and colours, that you can edit in Blender and bring back.</li>
<li><b>Keyframes</b>: make models and pictures move along a path, swing, fly in, or follow another model.</li>
<li>The <b>Triggers</b> tab: things that happen during a round, such as a fire on a KO, a shake on a knockdown, lightning now and then, or a scene change when someone wins.</li>
<li><b>Breakable props</b>, <b>breaking floors</b> that drop everyone to a lower level, and <b>platforms</b> fighters can stand on.</li>
</ul>
<p>A good way to work:</p>
<ol>
<li>Build the scene first (layers, depth, floor).</li>
<li>Add lights and haze so it reads as one place.</li>
<li>Add movement: keyframes, scrolling, pulses.</li>
<li>Add triggers last, and test them with <b>▶ Fire now</b> and <b>▶ Round</b>.</li>
<li>Check it in a real match with <b>▶ Load in match</b>.</li>
</ol>
<p>Some things only show in the game, not in the preview. Each article says when that's the case.</p>` },

  { s: "Stage editor: advanced", t: "Stage lights", k: "lights lamp point light key light sun moon light from below lava ambient shadow colour pulse flicker blink shimmer sweep on off strength reach depth", b: `<p>Lights shade the fighters and light up pictures and models. Open the <b>Lighting &amp; effects</b> tab and scroll to <b>Lights</b>.</p>
<ol>
<li>Pick a kind in the list next to <b>Lights</b>, then press <b>+ Add</b>.</li>
<li>Set its colour with the colour box on the light's card.</li>
<li>Drag <b>Strength</b> to set how bright it is.</li>
</ol>
<p>The four kinds:</p>
<ul>
<li><b>Point light</b>: a lamp, a torch or a glowing object. Set <b>Stage x</b> (along the stage, 0 is the middle), <b>Height</b> (above the floor) and <b>Reach</b>. <b>Depth</b> goes from -1 to 1: below 0 the light is behind the fighters and lights their edges, above 0 it is in front of them. While this section is open, point lights show as dots on the view.</li>
<li><b>Light from below</b>: a glow rising from the floor, for lava or water. Set where it runs with <b>From x</b> and <b>To x</b>.</li>
<li><b>Key light (direction)</b>: the sun or the moon. <b>Dir x</b>, <b>Dir y</b> and <b>Depth</b> point it.</li>
<li><b>Ambient (shadow colour)</b>: the colour of the shaded side of everything.</li>
</ul>
<p>Each light can move: pick <b>Steady</b>, <b>Pulse</b>, <b>Flicker</b>, <b>Blink</b>, <b>Shimmer (water)</b> or <b>Sweep (moves)</b>. Moving lights get <b>Speed</b>, <b>Offset</b> (so two torches don't flicker in step) and, for Sweep, <b>Swing</b> (how far it moves).</p>
<p>Untick <b>On</b> to switch a light off without deleting it, handy to compare. A light that is off can be switched on later by a trigger (a Light effect with an Intensity): it comes up from dark.</p>
<p>A stage can have up to 8 lights plus the ambient one. With no lights at all, the fighters look as they do on Training.</p>` },

  { s: "Stage editor: advanced", t: "Lights that ride on a moving layer", k: "light follows layer anchor car headlight drone moving light on picture x y", b: `<p>A point light can travel with a layer: a car's headlights, a lantern carried by a walker, a drone's spotlight. It bobs, turns and scrolls with the layer, in the game too, and it lights the fighters as it passes.</p>
<ol>
<li>Add a <b>Point light</b> in the <b>Lighting &amp; effects</b> tab.</li>
<li>In <b>Follows</b>, pick the layer.</li>
<li>Set <b>On picture x</b> and <b>On picture y</b>: where on the layer the light sits, in fighter pixels from the picture's centre (left and down are negative). For a model it's measured from the model's pivot.</li>
</ol>
<p>Things to know:</p>
<ul>
<li>The offset doesn't turn with a model. If a car turns round, a "headlight" offset stays on the same side.</li>
<li>For a beam you can see, make a long see-through cone model with a picture that fades along its length, give it the moving model as its <b>Parent</b>, and put a point light where the cone meets the ground.</li>
<li><b>(stays put)</b> in <b>Follows</b> unhooks the light again.</li>
</ul>` },

  { s: "Stage editor: advanced", t: "How lights shade the fighters and your pictures", k: "fireball test seam box light on fighters fighter lighting rim glow normal maps atmosphere darker water relief lights relief strength normal map picture", b: `<p>The top of the <b>Lighting &amp; effects</b> tab sets how this stage's lights look on the fighters. Most settings have <b>Game setting</b> (or ↺), which leaves it to the player's own choice in Game settings. The lights only reach the fighters when <b>Fighter shaders</b> is on in Game settings (Light on the fighters).</p>
<ul>
<li><b>Light on fighters</b>: whether the stage's lights shine on the fighters at all.</li>
<li><b>Fighter lighting</b>: <b>Rim glow</b>, <b>Normal maps</b> or both.</li>
<li><b>Rim glow style</b>: <b>Bold</b> (brighter, thicker edges) or <b>Classic</b>.</li>
<li><b>Atmosphere</b>: the stage's effects kit and glows, on or off.</li>
<li><b>Light</b>: how strongly lights shine on the fighters, in %.</li>
<li><b>Normal smoothing</b>: with Normal maps, how much the fighters' relief is smoothed, in %.</li>
<li><b>Darker</b>: makes the fighters darker so the lights stand out, for a dark stage (this stage only).</li>
<li><b>Water</b>: water reflections on the fighters from <b>Light from below</b> lights set to <b>Shimmer (water)</b>.</li>
</ul>
<h4>Light on your pictures</h4>
<p>Tick <b>Normal map (relief)</b> on a picture layer and its shapes catch the stage lights: sides facing a light brighten, sides facing away darken. In <b>Motion &amp; colour</b>:</p>
<ul>
<li><b>Relief strength</b>: how strongly the shapes show (1 normal, 0 none, 3 very strong).</li>
<li><b>Relief lights</b>: how many of the nearest, strongest lights shape it (0 = all). Set it to 1 on far-back sprites or ones that don't need every light. The look barely changes and the game does less work.</li>
</ul>
<p><b>Lit by special moves</b> on a layer makes fireballs, beams and hyper flashes light it up as they pass.</p>
<h4>Try it with the fireball</h4>
<p>Press <b>Fireball</b> above the preview, then drag the fireball over your stage. It lights the layers the way a special move does in a match. <b>Normal</b> or <b>Super</b> sets how big the move is. It is only in the preview and is never saved in the stage.</p>
<ul>
<li><b>A box or outline that stays dark</b> means two pictures are pasted together and only one has <b>Lit by special moves</b> ticked. Tick it on the other one too, such as an animated piece laid over the ground.</li>
<li><b>Nothing lights up</b> on layers far behind the fighters: moves don't reach that far, in the game either.</li>
</ul>` },

  { s: "Stage editor: advanced", t: "Effects kit: rain, snow, petals and more", k: "effects kit weather rain storm snow blizzard cherry blossoms petals sand embers lava cave mist drips sunset dust night fake rain splashes", b: `<p>The <b>Effects</b> list at the top of the <b>Lighting &amp; effects</b> tab adds moving effects borrowed from MvC2's own stages:</p>
<ul>
<li><b>Lava haze, glow and embers</b></li>
<li><b>Glowing pools and halos (from the lights below)</b></li>
<li><b>Cave mist and water drips</b></li>
<li><b>Sunset dust and sun glare</b></li>
<li><b>Blowing sand</b></li>
<li><b>Cherry blossoms</b></li>
<li><b>Storm clouds and rain</b></li>
<li><b>Night sky streaks and halos</b></li>
<li><b>Snow and blizzard</b></li>
</ul>
<p>The <b>Effects</b> value below it sets the strength in % (100 = as on the original stage). Where a kit uses lights, it shines in your stage's light colours.</p>
<p>The preview shows the kit moving, in the Regular and Hero Clash views (not in the 3D view). The final look is in the game: <b>▶ Load in match</b>.</p>
<p>A trigger can fade the kit in or out during a round (an <b>Effects kit</b> effect, see the triggers articles): stop the rain after a while, or start a snowstorm late in the fight.</p>
<h4>Fake rain splashes</h4>
<p>For splashes on the ground, use an animated picture layer standing on the floor:</p>
<ol>
<li>Draw a splash in a few stages (hit, crown, ring, fade) at many random spots, each spot starting at a different frame, so every frame has splashes at every stage.</li>
<li>Set the layer's <b>Floor</b> to <b>Over the floor</b>. Anything drawn below the layer's ground line then shows on the floor in front of it.</li>
</ol>` },

  { s: "Stage editor: advanced", t: "Haze: making far things fade into the air", k: "haze fog distance mist depth atmosphere amount from depth full at no haze", b: `<p>Real air makes far things paler. <b>Haze (distance)</b> in the <b>Stage</b> tab does the same: everything behind the fighters fades towards a colour with distance, which makes the stage feel deep.</p>
<ol>
<li>Pick the <b>Haze colour</b>. The sky's colour near the horizon usually works best.</li>
<li><b>Amount</b>: how much the farthest things fade (0 = off). 0.3 to 0.6 is a good start.</li>
<li><b>From depth</b>: where the haze starts. Just behind the fighters, such as -3, works well.</li>
<li><b>Full at</b>: the depth where the haze reaches its full amount, usually your farthest scenery.</li>
</ol>
<p>Tick <b>No haze</b> on any layer that must keep its own colours: the sky itself, a glowing beam, a moon.</p>
<p>A trigger can change the haze during a round with a <b>Haze</b> effect (its <b>Colour</b> and <b>Amount</b>): smoke rolling in as a fire grows, for example. Too much haze on a stage with breaking floors can make the lower floors all one colour.</p>
<h4>More depth tips</h4>
<ul>
<li>Put a few small props on the ground at different depths, with fighter shadows on them.</li>
<li>One narrow, dark object in front of the fighters (depth above 0) passing by as the camera moves gives a strong sense of depth.</li>
</ul>` },

  { s: "Stage editor: advanced", t: "Fighter shadows: the light, and changing it in a round", k: "fighter shadows light from light height darkness usual light sunset shadow flicker shadows effect", b: `<p><b>Fighter shadows</b> in the <b>Stage</b> tab sets the light that throws the fighters' shadows. The preview heroes show the shadow as you drag.</p>
<ul>
<li><b>Light from</b>: where the light is, seen from above, in degrees. 0 = in front of the fighters (shadows fall back), 90 = on the left, 180 = behind them (shadows come towards the camera: a sunset or a burning tree behind the fight), 270 = on the right.</li>
<li><b>Light height</b>: low = long shadows, 89 = right overhead.</li>
<li><b>Darkness</b>: 0 = no shadows, 1 = as usual, 1.5 = deep.</li>
<li><b>Usual light</b> goes back to the game's normal light.</li>
</ul>
<p>With the light behind the fighters (about 180), keep the height around 30 to 60 so the shadow pools near their feet.</p>
<h4>Changing shadows during a round</h4>
<p>Add a <b>Shadows</b> effect to a trigger. It can move the light (<b>Light from</b>, <b>Height</b>), change <b>Darkness</b>, and add <b>Flicker</b> (0 to 1), which makes the shadows sway like firelight. Examples:</p>
<ul>
<li>A fire behind the fight: the shadows swing round towards the camera and flicker.</li>
<li>Lightning on the left: <b>Light from</b> 110 for a very short hold (about 0.08 s).</li>
</ul>` },

  { s: "Stage editor: advanced", t: "Where fighter shadows land and bend", k: "shadows on wall floor bend climb as a wall as floor floor meets it auto where its pixels end at a row fighter shadows on it model", b: `<p>Fighter shadows only land on layers that allow it. Each picture layer has a <b>Shadows</b> list:</p>
<ul>
<li><b>No fighter shadows</b>: the default.</li>
<li><b>As a wall</b>: an upright surface. The shadow climbs it where it reaches it.</li>
<li><b>As floor</b>: the ground painted in the picture continues the stage floor, so the shadow lies flat on it.</li>
</ul>
<p>On 3D model layers, tick <b>Fighter shadows on it</b>.</p>
<h4>Making the shadow bend exactly where your floor meets a wall</h4>
<ol>
<li>Set the wall layer's <b>Shadows</b> to <b>As a wall</b>.</li>
<li>Set <b>Floor meets it</b> to <b>Auto: where its pixels end</b>.</li>
</ol>
<p>The editor reads the wall picture column by column: where the picture is see-through, the shadow stays on the floor; where its pixels start, the shadow climbs the wall. Curved or uneven bottom edges are followed exactly, shown as an orange line on the selected layer. See-through parts of the wall, like windows, take no shadow.</p>
<p>If the floor is painted into the wall picture (not see-through), use <b>At a row</b> and set <b>Floor meets it at</b> to the picture row where they meet, counted up from the picture's bottom.</p>
<p>Tip: if your painted floor is very deep, shadows may end before they reach the wall. A lower <b>Light height</b> makes them long enough to climb it.</p>` },

  { s: "Stage editor: advanced", t: "A sun that turns with a moving stage", k: "sun follows a layer sun direction turning scenery rotating stage river raft shadow follow", b: `<p>On a stage where the whole scenery turns (like a raft drifting round a bend), the fighters' shadows can turn with it, as if the sun stayed put in that world.</p>
<ol>
<li>Make the moving scenery a 3D model layer with keyframes.</li>
<li>Open the <b>Stage</b> tab, then <b>Advanced</b>.</li>
<li>Under <b>Sun follows a layer</b>, pick that model in <b>Layer</b>.</li>
<li>Optional: set <b>Sun direction</b> x, y and z: the sun's direction in the model's own space. Leave all three empty to use the <b>Fighter shadows</b> angle and height as they are at the model's start.</li>
</ol>
<p><b>None</b> goes back to the fixed light from <b>Fighter shadows</b>.</p>
<p>The player's own shadow setting in Game settings still applies.</p>` },

  { s: "Stage editor: advanced", t: "3D model layers: adding a model", k: "3d model obj import add model layer textures normal map height map replace model convert to pixel layer loose parts separate", b: `<p>A model layer is a real 3D object in your stage: it shows its sides as the camera moves, can spin, move on keyframes and hide things behind it.</p>
<ol>
<li>In the <b>Layers</b> tab, press <b>+ Add layer</b> and pick <b>🧊 Model layer</b>.</li>
<li>Pick the <b>.obj</b> file, and its pictures in the same file dialog. A picture named ..._normal or _nrm becomes the normal map, ..._height, _bump or _disp the height map, and any other picture the colour texture.</li>
<li>Place it with <b>Depth</b>, <b>X</b>, <b>Y</b> and <b>Scale</b>. <b>Z nudge</b> fine-tunes the depth. <b>Turn</b>, <b>Tilt</b> and <b>Roll</b> rotate it. <b>Scale X / Y / Z</b> stretch it along one of its own axes.</li>
</ol>
<p>On the card:</p>
<ul>
<li><b>Textures</b>: one row each for <b>Colour</b>, <b>Normal map</b> and <b>Height map</b>, with <b>+ Add</b> / <b>Replace…</b>, ✨ (make the map from the colour texture: bright = raised), ⬇ (download) and ✕ (remove). For a normal map made with ✨, 0.5 is gentle, 2 normal, 5 strong. <b>Bump</b> sets a height map's strength. If a model has both, the normal map wins.</li>
<li><b>Two-sided</b>: draws the inside and back faces too (leaves, flat cards, open shapes).</li>
<li><b>Loose parts</b>: the pieces that don't touch each other. Point at one to see it; <b>Separate</b> moves it to its own layer.</li>
<li><b>Convert to pixel layer</b> bakes the model into a flat picture as it looks now.</li>
<li>⋯ holds <b>⬇ Download model (.zip)</b>, <b>🧊 Replace model…</b> and <b>⧉ Duplicate</b>.</li>
</ul>
<p>Round models high in the frame show their underside; flatten them front to back with <b>Scale Z</b> (0.35 to 0.5).</p>` },

  { s: "Stage editor: advanced", t: "Model colours: vertex colours, textures, light and tint", k: "model colour color vertex colours texture tint stage light dark model brightness glowing parts recolour", b: `<p>A model's colour comes from two places, multiplied together:</p>
<ul>
<li><b>Vertex colours</b> stored in the .obj file itself. The game and the editor both read them. Many generated stages colour their models this way, with no texture at all.</li>
<li>A <b>Colour</b> texture (Textures section), wrapped on by the model's texture coordinates. With a texture, the vertex colours tint it; white vertices leave it unchanged.</li>
</ul>
<p>Then the card's settings change it further:</p>
<ul>
<li><b>Stage light</b>: how much the stage's lights shade it. 0 = only its own colours (good for glowing parts like lamps or molten metal), 1 = fully lit.</li>
<li><b>Tint</b> (in <b>Motion &amp; colour</b>): one colour multiplied over the whole model. The quickest recolour. ↺ goes back to white.</li>
<li><b>Brightness</b>: darkens it.</li>
<li><b>Opacity</b>: 0 invisible, 1 solid.</li>
</ul>
<p>Tip: a stone model's front faces get little of a key light shining from above, so it can come out much darker than a picture of the same stone. Lower <b>Stage light</b> (0.5 keeps more of its own colours) or use a lighter texture.</p>
<p>Plain vertex colour can look like plastic close up. Multiplying a rock or metal texture in helps.</p>` },

  { s: "Stage editor: advanced", t: "Editing a model in Blender and bringing it back", k: "blender round trip export import obj vertex colours color attribute vertex paint download model zip", b: `<h4>Out to Blender</h4>
<ol>
<li>On the model's card, ⋯ then <b>⬇ Download model (.zip)</b>: the .obj, an .mtl and its pictures.</li>
<li>In Blender 3.4 or newer: File &gt; Import &gt; Wavefront (.obj), not "OBJ (legacy)". The default axes are fine.</li>
</ol>
<h4>Seeing the vertex colours</h4>
<p>Blender imports them as a colour attribute but doesn't show them at first:</p>
<ul>
<li>In the viewport: Viewport Shading menu (top right of the 3D view) &gt; Color: <b>Attribute</b>.</li>
<li>In a material: Shading workspace, Shift+A &gt; Input &gt; <b>Color Attribute</b>, into the Principled BSDF's <b>Base Color</b>. The model looks white until you do this.</li>
</ul>
<h4>Recolouring</h4>
<ul>
<li>Read a colour: Vertex Paint mode (Ctrl+Tab), hover a part, press <kbd>S</kbd>.</li>
<li>Recolour a whole part: Edit Mode (<kbd>Tab</kbd>), <kbd>Alt</kbd>+<kbd>A</kbd>, hover the part, <kbd>L</kbd> selects it (<kbd>Shift</kbd>+<kbd>L</kbd> adds more). Switch to Vertex Paint, turn on face selection masking, pick a colour, then <kbd>Shift</kbd>+<kbd>K</kbd> fills the selection.</li>
</ul>
<h4>Back into the stage</h4>
<ol>
<li>File &gt; Export &gt; Wavefront (.obj) with <b>Geometry &gt; Colors</b> ticked, or the vertex colours are lost. Keep the default axes.</li>
<li>In the editor: ⋯ then <b>🧊 Replace model…</b> and pick the .obj (and its pictures, to replace those too).</li>
</ol>` },

  { s: "Stage editor: advanced", t: "Keyframes: making a model move", k: "keyframes key animation loop smooth linear hold edit key timeline yellow previous next model movement", b: `<p>Keyframes move a model along a path: a ship sailing by, a door swinging, a crane turning. Open the card's <b>Keyframes &amp; parent</b> section.</p>
<ol>
<li>Put the model where it should start.</li>
<li>Press <b>+ Key</b>. The first press makes a key at 0 s where the model is now, plus a second key 1 s later, and starts editing that new key.</li>
<li>While a key is being edited (<b>Editing key N</b>), the view holds at its time. Change the model's place, turn or scale on the card, or Shift+drag it in the view, or nudge it with the arrow keys.</li>
<li>Press <b>Done</b>, or ✎ on another key to edit that one.</li>
</ol>
<p>Each key row has its time in seconds, and how it moves on to the next key: <b>Smooth</b> (eases in and out), <b>Linear</b> (steady speed) or <b>Hold</b> (stays, then jumps). ✕ deletes a key; <b>Clear keys</b> removes them all.</p>
<p><b>Loop</b> is the animation's length in seconds. Make it a little longer than the last key and the model flows smoothly from the last key back to the first. 0 = it jumps back to the start after the last key.</p>
<p>Helpers while editing a key:</p>
<ul>
<li>Every value this key changes is yellow.</li>
<li>Under each value: the previous key's value (◀) and the next key's (▶).</li>
<li>A key doesn't need to set every value: the ones it leaves alone stay at the layer's own value.</li>
</ul>
<p>When no key is being edited, changing the place moves the whole path. The timeline under the preview marks the key times; the selected model's are yellow.</p>` },

  { s: "Stage editor: advanced", t: "Extra animations, Play once, and a model that flies in on cue", k: "animation new animation main play once once trigger fly in gate shard anims rename", b: `<p>A layer can have more than one animation. Its <b>Main</b> animation plays from the start of the stage. Others wait until a trigger starts them.</p>
<ol>
<li>In <b>Keyframes &amp; parent</b> (on pictures: <b>Keyframes</b>), open <b>Animation</b> and pick <b>+ New animation…</b>. Give it a name.</li>
<li>Add its keys with <b>+ Key</b> as usual. Pick <b>Main</b> to go back to the main one.</li>
<li>In a trigger, add a <b>Layer</b> effect on this layer and type the name in <b>Animation</b>. It plays from the moment the effect starts.</li>
</ol>
<p><b>✎ Rename this animation…</b> also renames it in your triggers. A model's children follow its new animation too.</p>
<h4>Something that happens once</h4>
<p>Tick <b>Play once</b> and the animation plays once and stays on its last key (on picture animations, its last frame). To have it fly in when something happens:</p>
<ol>
<li>Give the model its keys and tick <b>Play once</b>.</li>
<li>Set its <b>Opacity</b> to 0 so it's hidden until its moment.</li>
<li>Make a trigger with a <b>Layer</b> effect on it: <b>Opacity</b> 1 and <b>Play from start</b> ticked.</li>
</ol>
<p>Until a trigger plays it, a Play-once model sits at its last key, so hide it or put that last key off screen. Something flying at the camera needs its scale animated as well as its depth: a model keeps its on-screen size when only its depth changes.</p>` },

  { s: "Stage editor: advanced", t: "Parented models: hanging chains and moving parts", k: "parent child follow chain swing rattle pivot id wheels attached", b: `<p>A model can follow another: its <b>Parent</b>. It keeps where you placed it, and moves and turns with the parent around the parent's pivot. Its own keys and spins come on top. Use it for wheels on a train, a rider on a ship, or a chain.</p>
<p>Pick the parent in <b>Keyframes &amp; parent</b> &gt; <b>Parent</b>. <b>None</b> unhooks it.</p>
<h4>A hanging chain that swings and rattles</h4>
<ol>
<li>Make one model layer per link.</li>
<li>Set each link's <b>Parent</b> to the link above it.</li>
<li>Top link: a slow sway. Two keys turning <b>Roll</b> or <b>Tilt</b> a few degrees, <b>Loop</b> 5 to 6 s.</li>
<li>Every other link: a few quick, small, uneven keys of its own (about 1 to 2 degrees, <b>Linear</b>, 0.1 to 0.3 s apart). The jiggles add up down the chain, so the bottom swings most. That's the rattle.</li>
<li>Turn every other link 90 degrees (<b>Turn</b>) so they hook into each other like a real chain.</li>
</ol>
<p>Start the chain behind something solid, such as the stones of an arch, so you never see where it hangs from.</p>
<p>A child with a <b>Stage light</b> of 0 shows its own colours unlit while the body takes the stage lights: handy for lamps and engines on a moving machine.</p>` },

  { s: "Stage editor: advanced", t: "Models hiding behind other models", k: "models hide behind occlusion depth z nudge poke through flicker see-through opacity hide own far parts drawing order", b: `<p>A fully solid model (<b>Opacity</b> 1) hides any model behind it, whatever their order in the layer list, in the preview and in the game. A train passing behind a tower disappears behind it properly.</p>
<ul>
<li>A see-through model (opacity below 1, like a hologram or light beam) never hides another model.</li>
<li>Picture layers don't hide models. A model is drawn over every picture layer farther back than its own depth. Keep a moving model's path in front of the pictures it should pass behind, or make those buildings models too.</li>
</ul>
<h4>Thick or turned pieces poking through</h4>
<p>A model's depth is where its middle sits, and it can reach forward from there. A chain link turned 90 degrees can poke through the face of a stone arch just in front of it. Fix it with a slightly negative <b>Z nudge</b> (it moves back in the world) rather than changing <b>Depth</b>, which would also change how it sorts against the pictures.</p>
<h4>Flickering</h4>
<p>Two models at the same place and depth can flicker against each other. Let the parts reach into each other (a stalk into its cap). For glow cards, flat layered shapes, or a model whose own parts flicker, untick <b>Hide own far parts</b>: every face is then drawn in file order.</p>` },

  { s: "Stage editor: advanced", t: "Real alcoves in a flat wall", k: "alcove niche hole wall picture model behind statue see-through cut out", b: `<p>You can make a flat painted wall feel carved: cut holes in the picture and put 3D models behind it.</p>
<ol>
<li>In your wall picture, make the inside of each alcove fully see-through.</li>
<li>Add a 3D model of the curved niche at the same depth as the wall.</li>
<li>Put the niche model before the wall in the layer list, so the wall picture draws over its edges and hides the seams.</li>
<li>Statues or objects inside the alcoves can be 3D models too.</li>
</ol>
<p>A niche gets little light from the stage's key light, so its inside can go black. Raise its <b>Stage light</b> or use a brighter texture.</p>
<p>The same idea lines up a glowing overlay exactly with a model: put the model's front faces at z 0 and the glow picture at the same depth, size and place.</p>` },

  { s: "Stage editor: advanced", t: "How many 3D models fit", k: "vertex budget vertices triangles models limit won't show in the game too many triangles performance", b: `<p>The game can draw about <b>66,000 model vertices</b> a frame (a triangle is 3 vertices). The preview's top-right corner shows how many your stage needs, and turns red when it's over.</p>
<ul>
<li>On <b>Two-sided</b> models, triangles facing away from the camera count too (on other models they are free).</li>
<li>Hidden layers don't count.</li>
<li>Only triangles facing the camera and on screen count, but a tiling texture splits triangles and each piece counts.</li>
<li>A model used by two layers counts twice.</li>
</ul>
<p>When a frame goes over, whole models are left out, starting with the nearest. Their cards say <b>Won't show in the game</b>. A single model that is too big on its own says <b>Too many triangles for the game</b>.</p>
<p>To save vertices:</p>
<ul>
<li>Count everything that can be on screen at once, including models a trigger brings in (shards, debris).</li>
<li>Cut the busiest models first: fewer rings and segments on round things, fewer small pieces.</li>
<li>Draw only faces that can be seen; skip bottoms.</li>
<li>A see-through two-sided model only needs its outer surface.</li>
<li>Spend detail where outlines show; flatten the rest.</li>
</ul>
<p>Still models cost the preview almost nothing per frame; only moving ones are redrawn.</p>` },

  { s: "Stage editor: advanced", t: "Moving surfaces: lava, water and glowing pulses", k: "wave wave time wave spread slide texture across down lava water flow pulse pulse time pulse start pulse sharpness throb glow bob spin", b: `<p>A model card's <b>Motion &amp; colour</b> section brings surfaces to life.</p>
<h4>Bubbling lava, rippling water</h4>
<ul>
<li><b>Wave</b>: every corner of the model bobs up and down by this many units.</li>
<li><b>Wave time</b>: seconds per bob.</li>
<li><b>Wave spread</b>: how far out of step neighbouring corners are. 30 bubbles like MvC2's lava; 0 makes the whole surface rise and fall together.</li>
<li><b>Slide texture across</b> / <b>Slide texture down</b>: the picture flows over the model, in repeats per second. 0.03 is slow lava.</li>
</ul>
<p>Too much Wave can tear a model apart, so check it in the game.</p>
<h4>Glows that throb</h4>
<ul>
<li><b>Pulse</b>: 0 = steady, 1 = fades fully out and back.</li>
<li><b>Pulse time</b>: seconds per throb.</li>
<li><b>Pulse start</b>: where in the throb it starts. Give several glow layers different starts so they don't throb together.</li>
<li><b>Pulse sharpness</b>: 1 = a smooth throb; higher = a short flash with a longer dark gap.</li>
</ul>
<p>To make light travel along a model, split it into strips (one layer each, <b>Loose parts</b> &gt; <b>Separate</b> helps), give them the same <b>Pulse time</b>, and step <b>Pulse start</b> down a little from strip to strip.</p>
<h4>Other motion</h4>
<p><b>Spin</b>, <b>Spin (tilt)</b> and <b>Spin (roll)</b> keep turning it. <b>Bob</b>, <b>Bob time</b> and <b>Bob start</b> float it up and down; <b>Bob after</b> waits a number of seconds before the bob begins. <b>No shake</b> keeps it still when a trigger shakes the stage.</p>` },

  { s: "Stage editor: advanced", t: "Advanced settings on model cards", k: "advanced world position clock hand minute hour shapes poses shape times blend between shapes grow when zoomed out darken hero clash", b: `<p>Each model card has a folded <b>Advanced</b> section. A dot after its name means something in it is set. These are mostly used by the converted MvC2 stages; you'll rarely need them for your own.</p>
<ul>
<li><b>World position</b>: X, Y, Z and Scale become plain world units, with no correction for depth. The converter sets it on scenery that sails past. Turning it on or off moves the model a very long way, so leave it as it is.</li>
<li><b>Clock hand</b>: <b>Minute hand</b> or <b>Hour hand</b>. The model turns like a clock hand at your PC's time (added to <b>Tilt</b>). Build the hand pointing at 12 with Tilt 0.</li>
<li><b>Shapes</b>: only for models with extra shapes (more .obj files with the same vertices, made by the converter). <b>Shape times (ms)</b> sets how long each shows: one number for all, or a list such as 83, 83, 120 (the last one repeats). <b>Blend between shapes</b> slides each shape into the next instead of flipping like a flipbook.</li>
<li><b>Grow when zoomed out</b> (Hero Clash): as the camera zooms out, the model grows, so a big sky or backdrop never shows its edges. <b>Grow in depth too</b> also grows it front to back, wider by <b>Extra width</b>.</li>
<li><b>Darken</b> (with Grow on): as the camera zooms out, the model fades towards a colour by height, between <b>Darken from height</b> and <b>Darken to height</b>.</li>
</ul>
<p>Grow and Darken show in the preview's Hero Clash view. Don't use Grow on things that should look solid: they change size as the camera moves.</p>` },

  { s: "Stage editor: advanced", t: "Keyframes on picture layers", k: "picture layer keyframes path walk move along path x y scale image keys frame sheet in step", b: `<p>Picture layers can follow keyframes too: a cart rolling across, a balloon drifting up, a figure walking along a path.</p>
<ol>
<li>Open the picture layer's <b>Keyframes</b> section.</li>
<li>Press <b>+ Key</b>. The first press makes a key at 0 s where the layer is now, plus a second one 1 s later.</li>
<li>While a key is being edited (✎), the view holds at that moment and the layer's <b>X</b>, <b>Y</b> and <b>Scale</b> change that key. You can also Shift+drag it or nudge it with the arrow keys.</li>
<li>Set each key's time and how it moves on: <b>Smooth</b>, <b>Linear</b> or <b>Hold</b>.</li>
</ol>
<p>Without a key being edited, changing X, Y or Scale moves the whole path. The yellow marks on the timeline are the selected layer's keys.</p>
<p>Picture layers don't have a <b>Parent</b> or <b>Loop</b> box: after the last key the layer jumps back to the first one and the path starts over. For a smooth loop, make the last key the same as the first.</p>
<p>Walking figures: if the layer is an animated frame sheet, make its frame times add up to the same length as the path, so the steps and the movement stay in step.</p>
<p><b>Bob after</b> (Motion &amp; colour) is handy here: something that rides in on its keys and only then starts to float.</p>` },

  { s: "Stage editor: advanced", t: "A walker crossing the background (Copy gap)", k: "walker crossing scroll x copy gap repeat sideways ship bird troll fly across background moving small", b: `<p>To make something small walk or fly across the stage over and over (a troll, a ship, a flock of birds), let the picture scroll instead of drawing a huge mostly-empty picture.</p>
<ol>
<li>Crop the animation frames tightly around the walker.</li>
<li>Tick <b>Repeat sideways</b>.</li>
<li>In <b>Motion &amp; colour</b>, set <b>Scroll X</b> to its speed, in fighter pixels per second (+ = to the right).</li>
<li>Set <b>Copy gap</b> to the empty space you want between one copy and the next, in the picture's own pixels.</li>
</ol>
<p>Don't put the empty space inside the frames themselves. A 2048-wide frame that is mostly empty costs a huge texture (and more with a normal map) and can slow the game.</p>
<p><b>Scroll Y</b> with <b>Repeat up / down</b> does the same vertically: falling leaves, rising bubbles, a tiled wall.</p>
<p>Tip for slow far movers like ships: start them inside a visible gap, not hidden behind scenery, or players may never see them.</p>` },

  { s: "Stage editor: advanced", t: "A ride that starts with the fight", k: "ride journey moving background start with fight round start play from start train elevator", b: `<p>Layer animations and keyframes start when the stage loads, which is before the round begins. On a stage that travels (a train ride, an elevator, a raft), you usually want the journey to start with the fight.</p>
<ol>
<li>Open the <b>Triggers</b> tab and press <b>+ Trigger</b>.</li>
<li>Set its when to <b>Round start</b> with the value 0.</li>
<li>Add a <b>Layer</b> effect for each moving layer and tick <b>Play from start</b>.</li>
</ol>
<p>Use a <b>*</b> in the layer name to catch several layers with one effect, such as "Scenery*".</p>
<p>If the ride should only run once and then stop, tick <b>Play once</b> on those layers.</p>` },

  { s: "Stage editor: advanced", t: "Triggers: things that happen during a round", k: "triggers how to make trigger fire now round reset by itself wait in hold out effect envelope", b: `<p>The <b>Triggers</b> tab makes the stage change during a fight: a tree catches fire when the timer runs low, the stage shakes on a KO, lightning strikes now and then. Everything goes back at the next round.</p>
<ol>
<li>Press <b>+ Trigger</b> and give it a name.</li>
<li>Pick <b>when</b> it fires (see "Trigger kinds").</li>
<li>Set what it does: each trigger has one or more effects. <b>+ Effect</b> adds another, ✕ removes one.</li>
<li>Press <b>▶ Fire now</b> to see it in the preview. If a match is running on this stage in the game, it fires there too.</li>
</ol>
<p>Every effect has four timings, in seconds:</p>
<ul>
<li><b>wait</b>: before it starts.</li>
<li><b>in</b>: how long it takes to come in.</li>
<li><b>hold</b>: how long it stays at full. -1 = until the round ends.</li>
<li><b>out</b>: how long it takes to go back.</li>
</ul>
<p>Buttons at the top of the tab:</p>
<ul>
<li><b>▶ Round</b>: plays a round in fast motion (the timer counts 99 to 0 in about 30 s), so start, timer and random triggers fire in order. KO and hyper triggers need <b>▶ Fire now</b>.</li>
<li><b>Reset</b>: undoes every fired trigger, in the preview and in the game.</li>
</ul>
<p>Untick <b>by itself</b> while you build a trigger: it then fires only from its ▶ button. ↑ and ↓ reorder the list.</p>
<p>Tip: to make something appear, give the layer opacity 0 (hidden layers cost nothing in the game), then fade it in with a trigger.</p>` },

  { s: "Stage editor: advanced", t: "Trigger kinds: when a trigger fires", k: "when fight % timer runs low round start ko hyper after a trigger now and then random knockdown camera passes round end winners losers only by hand only near every one after", b: `<ul>
<li><b>Fight %</b>: when the fight is this % over, following the losing team's damage (100 = a team is KO'd). In Hero Clash with lives, it counts every life. The best choice for things that build up over a match, because it always plays out by the end.</li>
<li><b>Timer runs low</b>: at this % of the round's time left. Matches often end with the timer only half down, so values below about 50 rarely happen.</li>
<li><b>Round start</b>: this many seconds after the fight starts. For a timed change ("dusk at 34 s"), use this.</li>
<li><b>KO</b> / <b>Hyper</b>: the 1st, 2nd... of the round.</li>
<li><b>After a trigger</b>: this many seconds after another trigger fired.</li>
<li><b>Now and then</b>: about every this many seconds (lightning). Tick <b>every time</b> to keep going.</li>
<li><b>Knockdown</b>: a fighter is knocked down and hits the floor. With <b>and every one after</b>, the number is the shortest gap in seconds before it can fire again.</li>
<li><b>Camera passes</b>: the Hero Clash camera crosses a line (see "Camera triggers").</li>
<li><b>Round end</b>: the moment the round is decided. Pick a character and <b>wins</b> or <b>loses</b> to fire only then; <b>anyone</b> + <b>wins or loses</b> fires every round end.</li>
<li><b>Only by hand</b>: only the ▶ button fires it.</li>
</ul>
<p><b>and every one after</b> (on KO, Hyper, After, Knockdown and Camera) makes the trigger fire again each time.</p>
<h4>Only near a spot</h4>
<p><b>Hyper</b> and <b>Knockdown</b> have <b>only near</b>: tick it, then set <b>x</b> (stage units, minus = left) and <b>±</b> (how close). A hyper fires it when a fighter is that close while a hyper runs (once per hyper). A knockdown fires it when the fighter who went down is that close. Type a name in <b>layer</b> to measure from a moving layer instead, such as a walking figure.</p>` },

  { s: "Stage editor: advanced", t: "Trigger effects: what a trigger can change", k: "effects layer opacity tint bright scale move play from start restart frames streak animation solid light haze sky colour shake flash shadows fighters sound effects kit gravity low floaty heavy wildcard", b: `<p>Pick an effect's target in its first list:</p>
<ul>
<li><b>Layer</b>: type the layer's name. A <b>*</b> matches many ("Brazier*" = every layer starting with Brazier; "Brazier*glow" works too). Leave a box empty to keep that value as it is. It can change <b>Opacity</b>, <b>Tint</b>, <b>Bright</b> (0 to 1, it can only dim), <b>Scale</b>, and move it (<b>Move x</b>, <b>y</b>). <b>Play from start</b> restarts its animation; <b>Restart frames</b> restarts only its picture frames; <b>Animation</b> starts one of its named animations. <b>Streak</b> (0 to 1) tears the picture into glitchy rows, like a hologram wipe (not shown in the preview). <b>Solid</b> switches a platform on or off.</li>
<li><b>Light</b>: pick the light by its number. Change <b>Colour</b>, <b>Intensity</b> and <b>Reach</b>.</li>
<li><b>Haze</b>: its <b>Colour</b> and <b>Amount</b>.</li>
<li><b>Sky colour</b>: the background colour behind everything.</li>
<li><b>Shake</b>: how far the stage shakes, in fighter pixels. The fighters stay put.</li>
<li><b>Flash</b>: a colour flash. <b>over fighters</b> puts it in front of them; <b>glow</b> brightens instead of painting over.</li>
<li><b>Shadows</b>: moves the fighters' shadow light, with optional <b>Flicker</b>.</li>
<li><b>Fighters</b>: tints the fighters (<b>Colour</b>, <b>Amount</b>) and brightens them (<b>Glow</b>). A quick blue-white flash with lightning, orange as a fire grows.</li>
<li><b>Sound</b>: plays a sound (see "Stage sounds").</li>
<li><b>Effects kit</b>: fades the rain, snow, petals and so on to <b>Amount</b> (0 to 1) over the <b>in</b> time.</li>
<li><b>Gravity</b>: how fast fighters fall, compared to normal. 0.6 gives high, floaty jumps and long juggles, 1.5 pulls everybody down fast. A long <b>in</b> time (2 or 3 seconds) makes it change smoothly. It works in Hero Clash and Boss Clash and is felt in the game, not in the preview. Show it on the stage too, for example with rocks that lift off the ground.</li>
</ul>
<p>Tips: tick <b>Additive</b> on fire, glow and lightning layers so they add light. Tick <b>No shake</b> on ground layers; the fighters and the floor never shake, so shaking ground looks like it slides under their feet.</p>` },

  { s: "Stage editor: advanced", t: "Chains and random choices: Needs, Group and Pick one from", k: "needs chain group pick one from random choice scene roulette danger room after a trigger order story", b: `<h4>Needs: one thing after another</h4>
<p>Set <b>Needs</b> to another trigger, and this one only fires once that one has fired. Lightning only after the fire has started; a breakable on floor 2 only after "Floor landed 2". For a fixed delay, use the when <b>After a trigger</b> instead.</p>
<p>With these you can tell a story over a round: ice groans at Fight 8 %, cracks glow at 22 %, the forge wakes at 40 %, the gate bursts at 58 %, meltwater 6 s after that.</p>
<h4>Random choices</h4>
<p>To have the stage pick one of several outcomes, such as a different scene each time:</p>
<ol>
<li>Make one trigger per choice. Untick <b>by itself</b> on each, and type the same name in <b>Group</b> on all of them, for example "scene".</li>
<li>Make the trigger that causes the change (Round start, Knockdown, KO, Now and then...) and set its <b>Pick one from</b> to that group.</li>
</ol>
<p>Each time it fires, one random member of the group fires too, never the one that fired last. A group member's card says which trigger picks from it, or that nothing does yet. <b>▶ Fire now</b> on the picker makes the pick right away and the status bar says which it chose.</p>
<p>Tip: name each scene's layers with a prefix ("Jungle: ...") and use "Jungle:*" in the effects. Each scene trigger fades its own layers in (hold -1) and the other scenes' layers out.</p>` },

  { s: "Stage editor: advanced", t: "Camera triggers (Hero Clash)", k: "camera passes trigger hero clash pan line direction takes turns ninjas", b: `<p>A trigger can fire when the Hero Clash camera pans past a spot: something moves out of the way, birds take off, ninjas jump to the other side.</p>
<ol>
<li>Set the trigger's when to <b>Camera passes</b>.</li>
<li>Type the line's x (stage units; minus = left of the middle).</li>
<li>Pick the direction: <b>right</b> or <b>left</b>.</li>
<li>Tick <b>and every one after</b> to fire on every crossing.</li>
</ol>
<h4>Two triggers taking turns</h4>
<p>For something that moves to whichever side the camera goes:</p>
<ul>
<li>Use two lines a little apart, such as +150 going right and -150 going left.</li>
<li>Set each trigger's <b>takes turns with</b> to the other.</li>
<li>If things start on the left, give the left one <b>Needs</b> = the right one.</li>
</ul>
<p>Only Hero Clash moves the camera like this; in other modes these triggers never fire. To see where the camera goes, use <b>Follow camera</b> in the preview's Hero Clash view and drag the fighters around.</p>` },

  { s: "Stage editor: advanced", t: "Stage sounds", k: "sound effect trigger sound loop volume pan choose ambient rules voices recorded impacts explosions thunder crackle", b: `<p>A trigger's <b>Sound</b> effect plays a sound once when the effect starts (after its <b>wait</b>: thunder 0.2 s after the lightning flash).</p>
<ol>
<li>Add an effect and set its target to <b>Sound</b>.</li>
<li><b>Choose…</b> any sound file your browser can read (wav, mp3, ogg...). It is saved in the stage's folder as a .wav, 60 s at most. <b>▶</b> next to it plays it.</li>
<li><b>Volume</b> is times the game's sound-effect volume (0 to 2). <b>Pan</b> goes from -1 (left) to 1 (right).</li>
</ol>
<p>Tick <b>Loop</b> and it loops while the effect is on, its volume following in / hold / out: a fire's crackle that fades in. Loops of the same file share one voice, so a later trigger can turn a loop down or off. The stage's ambient sound counts too: a storm trigger can turn the wind up.</p>
<p>The preview plays sounds while triggers run (<b>▶ Round</b>); with the game on this stage, the game plays them instead.</p>
<h4>What makes good stage sounds</h4>
<ul>
<li>Use impacts, explosions, machines, struck bells, creatures and other sounds unique to your stage.</li>
<li>Voices are fine when they're real: your own recordings or proper voice effects. Avoid computer-made voices; they come out creepy.</li>
<li>No chimes, jingles or music-like loops: the stage music is the music.</li>
<li>No sound on hyper combos; the game plays its own.</li>
<li>No hiss or static. Soft, low sounds work best.</li>
<li>Keep loops seamless and one-shots short. Fewer good sounds beat many.</li>
</ul>` },

  { s: "Stage editor: advanced", t: "Breakable props", k: "breakable destructible prop smash break hyper only near knockdown debris burst broken base", b: `<p>There is no separate "breakable" switch: a breakable prop is a few layers and one trigger. Here's how to make a crate that smashes when a hyper combo goes off next to it.</p>
<ol>
<li><b>The prop</b>: the whole crate as a normal layer.</li>
<li><b>The burst</b>: an animated layer of it flying apart, at the same place. Tick <b>Play once</b> and set its <b>Opacity</b> to 0.</li>
<li><b>The broken base</b>: what's left on the ground, at opacity 0.</li>
<li>Make a trigger with when <b>Hyper</b>, tick <b>only near</b>, type the prop's layer name in <b>layer</b>, leave <b>x</b> at 0 and set <b>±</b> to how close a fighter must be.</li>
<li>Add effects:
<ul>
<li>The prop: <b>Opacity</b> 0, <b>hold</b> -1.</li>
<li>The burst: <b>Opacity</b> 1 and <b>Play from start</b>.</li>
<li>The broken base: <b>Opacity</b> 1, <b>hold</b> -1.</li>
<li>A <b>Shake</b> and an impact <b>Sound</b>.</li>
</ul></li>
</ol>
<p>Test it with <b>▶ Fire now</b>. Everything is back in one piece at the next round.</p>
<p>Use <b>Knockdown</b> with <b>only near</b> instead if it should break when someone is slammed into it. On a stage with a breaking floor, set the trigger's <b>Needs</b> to "Floor landed 2" for a prop that lives on the second floor.</p>
<p>Make the break bits match the prop they came from, and keep the base looking finished.</p>` },

  { s: "Stage editor: advanced", t: "Breaking floors: setting one up", k: "breaking floor floor break fall lower floor landings hero clash breaks drop fall height landing gap wait fall gravity floor break move", b: `<p>A breaking floor cracks after hard landings (throws, knockdowns) and finally gives way: everyone falls to the floor below. It works in regular matches and in Hero Clash, and the camera rides the fall down with the fighters.</p>
<p>First ask: does falling down make sense here? A basement, a mine, a cave or a building's floors work well. Each lower floor must make sense under the one above (no open sky under the ground). Most outdoor stages on flat ground don't need one.</p>
<ol>
<li>Paint (or build) the lower floors below the first one, an equal distance apart.</li>
<li>Open the <b>Stage</b> tab, <b>Advanced</b>, and tick <b>The floor breaks after hard landings</b>.</li>
<li>Set the values:
<ul>
<li><b>Landings</b>: hard landings per break in regular matches. <b>Landings (Hero Clash)</b>: the same in Hero Clash, where six fighters land far more often (6 is a good start).</li>
<li><b>Breaks</b>: how many times it breaks in a round. A new round starts on the top floor.</li>
<li><b>Drop</b>: how far apart your floors are, in stage units.</li>
<li><b>Fall height</b>: how high the fighters are lifted when it breaks (higher = a longer fall).</li>
<li><b>Landing gap</b>: seconds between two landings that count.</li>
<li><b>Wait</b>: how long the break waits for nobody to be lying on the floor.</li>
<li><b>Fall gravity</b> (Hero Clash): smaller = a slower, floatier fall (0.45 is the default).</li>
</ul></li>
</ol>
<p>Each layer has a <b>Floor break move</b> value: 1 moves with the floors, 0.5 for a far sky that moves half as far, 0 stays put (crack overlays). The boxes <b>3D models move with the break</b>, <b>Platforms move with the break</b> and <b>Repeat up / down stays on its floor</b> are ticked for new breaking floors; place each floor's models, ledges and repeated pictures on their own floor.</p>` },

  { s: "Stage editor: advanced", t: "Breaking floors: cracks, effects and previewing the fall", k: "floor crack floor break floor landed trigger names preview floor fall slider fire now test break", b: `<h4>Effects on cracks, breaks and landings</h4>
<p>The breaking floor fires triggers by their name, if your stage has them. Untick <b>by itself</b> on these so they only fire when the floor calls them:</p>
<ul>
<li><b>Floor crack 1-1</b>, <b>Floor crack 1-2</b>...: each counted landing on floor 1 (crack overlays fading in, dust, a small shake).</li>
<li><b>Floor break 1</b>: floor 1 gives way (flash, big shake, a break sound, the hole).</li>
<li><b>Floor landed 2</b>: everyone has landed on floor 2. Good for effects that greet the new floor, and as a <b>Needs</b> for things that belong to it.</li>
</ul>
<p>In Hero Clash the crack triggers are spread over its larger number of landings.</p>
<h4>Previewing</h4>
<ul>
<li><b>Preview floor</b> (Stage &gt; Advanced) shows the stage as it looks on each floor.</li>
<li>The <b>Fall</b> slider stops anywhere between floors, as the game draws it. Look for pieces poking through, gaps, and sky showing between floors. Check at the regular camera too, which is closer than Hero Clash's.</li>
<li><b>▶ Fire now</b> on a "Floor break" trigger plays its effects and drops the preview to the next floor. <b>Reset</b> goes back to the top.</li>
<li>With the game in a match on this stage, Fire now breaks the floor in the game too.</li>
</ul>
<h4>Tips</h4>
<ul>
<li>Breaks should be slow and readable. Cover each join between floors with a solid, ragged picture so no sky shows mid-fall.</li>
<li>Bits of broken floor should look like the floor they came from.</li>
</ul>` },

  { s: "Stage editor: advanced", t: "Platforms fighters can stand on", k: "moving platform lift elevator ferry ride carry moving hurt box boxes follow the movement sticky edge walk off fall off ledge guard hurt box damage knockback trap kill box void pit hole lava spikes no floor floating spawn point start place respawn collision box boxes collider wall ceiling stairs steps ramp slope solid floor platform ledge stand jump through drop through standing line platform starts off solid hero clash platforms on off", b: `<p>Set <b>Heroes can stand on it</b> to <b>Platform</b> on a picture layer (its card, <b>Platform &amp; collision boxes</b>) and in Hero Clash fighters can stand on it: they jump up through it from below, land on top, tap down twice quickly to drop through (computer fighters drop by crouching), or walk off its end and fall. <b>Platform, no dropping</b> is the same, but double tap down does nothing: use it over a pit, where a slip would cost a life. Holding down to crouch, crouching attacks and super jumps keep them on it.</p>
<ul>
<li>A dotted red line in the preview shows where they stand.</li>
<li><b>Standing line</b> moves that line down from the picture's top edge, in the picture's pixels: for a platform drawn with a top face or some depth.</li>
<li>Keep platforms near the fighters' depth (-1 to +1) and untick <b>Repeat sideways</b>.</li>
<li>Platforms work in Hero Clash matches only. In other modes the layer is just a picture.</li>
<li>Players can switch platforms off for a Hero Clash match: <b>Y</b> on the stage selector (PLATFORMS ON / OFF in its footer). Off hides platform layers and nobody stands on them. The Danger Room has its own <b>Platforms</b> setting instead. In the editor, the <b>Platforms: on</b> button above the preview shows the stage with or without its platform layers (preview only).</li>
<li>If your stage can't be played without its platforms, for example one with several storeys, tick <b>Platforms always on</b> in its Stage settings. Neither setting turns them off there, the stage selector says <b>PLATFORMS ALWAYS ON</b>, and its pictures always show them. Arcade and regular matches still have no platforms.</li>
        <li><b>Collision boxes</b> (a layer's card) are solid from every side, in Hero Clash: walls, ceilings, stairs and ramps. The difference: a <b>platform</b> is jumped up through from below and dropped through with a double tap down; a <b>collision box</b> stops the jump from below, so fighters get on top from its left or right, and double tap down does nothing. <i>Edit on the preview</i>, then drag to draw a box, drag it to move it, its edges to resize it, and the round handle to tilt it into a ramp. Fighters walk up steps to 24 high (at least 40 wide) and slopes to 50 degrees. <b>Boxes: on</b> above the preview shows or hides them. Fireballs and beams pass through.</li>
        <li><b>Spawn points</b> (on the Stage tab): <i>Set spawn points</i> and drag the markers to where fighters can start in Hero Clash, on a box or ramp too. No point belongs to a player: everyone starts at a random one, and a hero with a new life comes back at a random one away from the others. A point whose ground is gone at that moment (a trigger took it away) is skipped. Six is the minimum; add more for more variety. In Team Play each team starts on its own side.</li>
        <li><b>Kill boxes</b> (a layer's Collision boxes, <i>+ Kill box</i>): whoever touches one is K.O.'d and loses a life. Use them for lava or spikes; a trigger can switch them on and off like the solid ones. A kill box that reaches below the floor is a pit: the floor has a hole there.</li>
        <li><b>Sticky edges</b> (a tick box on a layer with a platform or boxes): nobody walks or dashes off its edges. Heroes leave by jumping, or when they are hit or thrown off. On a layer with a pit it guards the floor beside the pit.</li>
        <li><b>Hurt boxes</b> (<i>+ Hurt box</i>): spikes, fire, saws. Touching one takes the health you set and knocks the hero back, at most once a second. The knockback (Light to Huge) is how far they fly sideways, <b>Launch</b> how high, in stage units: a fighter is about 120 tall, 300 to 500 is a big hit, 0 leaves the height to the knockback.</li>
        <li><b>Moving platforms and boxes</b>: on a layer that moves, tick <b>Platform and boxes follow the movement</b>. They go along with its keyframes, bob, scroll, spin and triggers. Heroes standing on a platform or a solid box ride with it, a moving wall pushes them, and a moving hurt box throws them the way it is going. Play the timeline to see them move. The boxes stay level when the layer turns; of a repeated picture only the middle copy has them. Keep rides slow enough to fight on: about 100 to 300 units a second.</li>
        <li><b>Floating stage</b>: tick <i>No floor</i> (Stage tab, Floor), draw your floating ground as a layer, give it a collision box and set the spawn points on it. Whoever falls off is K.O.'d.</li>
        <li><b>Solid ground first, floating ground after the floor breaks</b>: on a stage with a breaking floor, tick <i>No floor</i> and set <b>From floor</b> to 2. Floor 1 keeps its normal ground; from floor 2 on, heroes stand only on your collision boxes and can fall off. Pick floor 2 in <b>Preview floor</b> to place its boxes, and give each spawn point the number of the <b>Floor</b> it belongs to. Nobody drops into a gap while the floor breaks: heroes are moved over solid ground on the way down.</li>
</ul>
<h4>Switching platforms on and off in a round</h4>
<ol>
<li>Tick <b>Platform starts off</b> on the layer. The preview shows it as an orange dotted line.</li>
<li>Make a trigger with a <b>Layer</b> effect on it and set <b>Solid</b> to <b>on</b>. It becomes solid from the effect's <b>wait</b> on, until the round ends.</li>
<li>Solid doesn't fade, so fade the picture in with <b>Opacity</b> in the same effect. Set <b>wait</b> to when it's in place.</li>
</ol>
<p>Example: a ledge that slides in when everyone lands on floor 2 ("Floor landed 2"). <b>Solid</b> <b>off</b> takes a platform away again.</p>
<p>With a breaking floor and <b>Platforms move with the break</b> ticked, put each floor's ledges at that floor's height. Nobody can stand on platforms during the fall.</p>` },

  { s: "Stage editor: advanced", t: "Drawing-order tricks: soft edges, planted props, near things behind fighters", k: "soften edges snow patches over the floor cut at its depth plant sword post drawn behind fighters behind flag behind the floor floor setting", b: `<h4>Softening a hard edge on the floor</h4>
<p>Where two floor looks meet (stone and snow, sand and water), a straight line looks fake. Make a long strip of loose patches, tick <b>Repeat sideways</b>, set its <b>Floor</b> to <b>Over the floor</b>, and place it at the depth where the two meet.</p>
<h4>Planting things in the ground</h4>
<p>For a sword, post or sign stuck in the ground near the fighters:</p>
<ol>
<li>Give it a depth just behind them (-1.5 to -3).</li>
<li>Set its <b>Floor</b> to <b>Over, cut at its depth</b>.</li>
<li>Set <b>Y</b> a few pixels below 0. The part below the ground line is hidden, so it looks pushed into the earth.</li>
</ol>
<p>A grass layer slightly nearer hides the join.</p>
<h4>The Floor setting</h4>
<ul>
<li><b>Auto (by depth)</b>: layers at or behind the floor's far edge are drawn under the floor; nearer ones stand on it.</li>
<li><b>Behind the floor</b>: the floor always covers it (boats far out at sea).</li>
<li><b>Over the floor</b>: drawn after the floor, whatever its depth.</li>
<li><b>Is the floor (ground picture)</b>: the picture is the ground itself.</li>
</ul>
<h4>Near, but behind the fighters</h4>
<p>A layer with a depth above 0 is normally drawn in front of the fighters. Tick <b>Drawn behind fighters</b> to keep it behind them while it still scrolls faster than they do: fire or rubble just in front of the floor.</p>` },

  { s: "Stage editor: advanced", t: "Danger Room: a stage that cycles through others", k: "danger room simulator cycle switch stages hologram playlist random switch every transition", b: `<p>The <b>Danger Room Simulator</b> stage starts on a random stage and, every so often, a hologram grid flashes up and the room turns into the next one. Every stage plays once before any comes back. Pick it on the stage selector's DANGER ROOM tab.</p>
<p>To choose what it cycles through, open <b>Danger Room</b> in the Party Editor (under Stages):</p>
<ol>
<li>Tick the stages you want (<b>Tick all</b> / <b>Untick all</b> help). MVC2 marks a rebuilt MvC2 stage.</li>
<li><b>Time per stage</b>: the stage's own time, <b>Random (10 - 30 s)</b>, or 15 to 60 s.</li>
<li>Narrow it down with <b>Floor breaks</b>, <b>Favourites only</b> and the tab boxes. <b>Platforms</b> sets On, Off or Random per stage for Hero Clash.</li>
<li>The <b>Music</b> tab picks the songs, and with <b>Next song</b> whether the song changes when it ends or when the stage changes.</li>
<li><b>Transition</b>: how fast the hologram comes and goes, from <b>Fast</b> to <b>Very slow</b>.</li>
<li>Press <b>Confirm</b> (at least two stages must be in the rotation). The next Danger Room match uses it.</li>
</ol>
<p>Inside one stage you can get a similar effect with triggers: scene layers grouped by name, a <b>Group</b> per scene and a trigger that uses <b>Pick one from</b> (see "Chains and random choices"), plus a <b>Streak</b> effect for the hologram wipe.</p>` }
]);
