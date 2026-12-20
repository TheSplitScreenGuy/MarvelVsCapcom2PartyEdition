GUIDE_PARTS.push(...[
  { s: "Stage editor: advanced", t: "Making stages with your own AI", k: "ai assistant claude chatgpt codex cursor agent automation api script stage.json mcp", b: `<p>Every stage in this editor is plain files, so an AI assistant that can read and write files (Claude Code, Codex, Cursor, a local model with file tools) can build stages the same way the Party Edition's own stages were made. There are two ways in, and most people use both.</p>
<h4>1. Writing the stage's files</h4>
<p>A custom stage is a folder in the game folder: <code>party_stages\\custom\\&lt;stage-id&gt;\\</code>. It holds:</p>
<ul><li><code>stage.json</code>: the stage itself: its name, tabs, sizes, every layer (pictures, pixel layers, 3D models), lights, effects, triggers, platforms and floor breaks.</li>
<li>The pictures (<code>.png</code>), 3D models (<code>.obj</code>) and sounds (<code>.wav</code>) that <code>stage.json</code> names.</li></ul>
<p>The easiest way to learn the format is to let the AI read a finished stage: open one of the Party Edition stages' folders and have it study its <code>stage.json</code> next to how the stage looks in this editor. Then ask it to make a new folder with its own id, and open the stage here to check it.</p>
<h4>2. The editor's local connection</h4>
<p>While the editor (or the game) runs, it answers on <code>http://127.0.0.1:8765</code>, only to programs on this PC. Every request must send the header <code>X-Party-Editor: 1</code>.</p>
<ul><li><code>GET /api/cstage</code>: the list of stages (and which one a running match uses).</li>
<li><code>GET /api/cstage/&lt;id&gt;</code>: a stage's <code>stage.json</code>; <code>POST</code> to the same address saves a new one (the folder is made if needed, and a stage in a running match reloads at once).</li>
<li><code>POST /api/cstage-up/&lt;id&gt;/&lt;file&gt;/&lt;offset&gt;</code>: uploads a picture (.png), model (.obj) or sound (.wav) in pieces of up to 4 MB (offset 0 starts the file). File names use only letters, digits, - _ and dots.</li>
<li><code>POST /api/cstage/&lt;id&gt;/fire/&lt;n&gt;</code> and <code>/reset</code>: set off trigger number n (counting from 1) or undo them, like the Fire and Reset buttons, while a match in the game is on that stage (otherwise they answer 409), to test cracks, floor breaks and hyper effects.</li></ul>
<h4>Tips for good results</h4>
<ul><li>Ask the AI to plan first: a theme, a colour palette, one strong centrepiece per floor and a list of triggers, before it draws anything.</li>
<li>Have it check the stage in both views: the regular camera shows a small part of the stage; Hero Clash zooms out to about three times as much, so the edges must look finished too.</li>
<li>Stage sounds work best as impacts, explosions and one-off sounds. Avoid computer-generated voices and music loops (the stage's music is chosen separately).</li>
<li>Always look at it yourself in the preview and in a match: an AI can't tell that something looks wrong until it sees a picture.</li></ul>` },
]);
