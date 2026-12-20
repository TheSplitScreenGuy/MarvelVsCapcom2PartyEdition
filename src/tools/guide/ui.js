// The Guide (user 2026-12-16: "a guide in the editor... every feature in detail with some articles and how to use,
// divided by sections that make sense, and add a search bar"): the menu's Guide button opens a big window, sections and
// articles on the left, the article on the right, a search box on top (title words count most, then keywords, then the
// text; every word must match somewhere). Articles: GUIDE_PARTS below (s section, t title, k keywords, b body HTML).
const GUIDE_ORDER = ["Getting started", "Playing the Party Edition", "Characters", "Music", "Stage editor: basics",
  "Stage editor: advanced", "Other stage pages", "Presets", "Game settings"];
const guide = { cur: -1, q: "" };
function guideText(a) { if (a._txt === undefined) { const d = document.createElement("div"); d.innerHTML = a.b; a._txt = d.textContent.replace(/\s+/g, " "); } return a._txt; }
function guideSections() {
  const secs = [...new Set(GUIDE_PARTS.map(a => a.s))];
  secs.sort((x, y) => (GUIDE_ORDER.indexOf(x) + 1 || 99) - (GUIDE_ORDER.indexOf(y) + 1 || 99));
  return secs;
}
function guideSearch(q) {
  const words = q.toLowerCase().split(/\s+/).filter(w => w.length > 1);
  if (!words.length) return null;
  const hits = [];
  GUIDE_PARTS.forEach((a, i) => {
    const t = a.t.toLowerCase(), k = (a.k || "").toLowerCase() + " " + a.s.toLowerCase(), x = guideText(a).toLowerCase();
    let score = 0;
    for (const w of words) {
      const s = (t.includes(w) ? 10 : 0) + (k.includes(w) ? 4 : 0) + Math.min(5, x.split(w).length - 1);
      if (!s) return;   // every word must match somewhere
      score += s;
    }
    hits.push({ i, score });
  });
  hits.sort((p, q2) => q2.score - p.score);
  return { words, hits };
}
function guideEsc(s) { return s.replace(/[&<>"]/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" }[c])); }
function guideSnippet(a, words) {
  const x = guideText(a), lx = x.toLowerCase();
  let at = -1;
  for (const w of words) { at = lx.indexOf(w); if (at >= 0) break; }
  const from = Math.max(0, at - 50), s = (from ? "…" : "") + x.slice(from, from + 150) + (from + 150 < x.length ? "…" : "");
  let h = guideEsc(s);
  for (const w of words) h = h.replace(new RegExp("(" + w.replace(/[.*+?^${}()|[\]\\]/g, "\\$&") + ")", "gi"), "<mark>$1</mark>");
  return h;
}
function guideList() {
  const box = document.querySelector("#guideDlg .gList");
  const r = guideSearch(guide.q);
  box.innerHTML = "";
  if (r) {
    const n = document.createElement("div"); n.className = "gCount";
    n.textContent = r.hits.length ? r.hits.length + (r.hits.length === 1 ? " article" : " articles") : "Nothing found. Try other words.";
    box.appendChild(n);
    for (const h of r.hits) {
      const a = GUIDE_PARTS[h.i], b = document.createElement("button");
      b.className = "gItem gHit" + (h.i === guide.cur ? " on" : "");
      b.innerHTML = `<span class="gSec">${guideEsc(a.s)}</span><b>${guideEsc(a.t)}</b><span class="gSnip">${guideSnippet(a, r.words)}</span>`;
      b.onclick = () => guideShow(h.i);
      box.appendChild(b);
    }
    return;
  }
  for (const s of guideSections()) {
    const head = document.createElement("div"); head.className = "gHead"; head.textContent = s;
    box.appendChild(head);
    GUIDE_PARTS.forEach((a, i) => {
      if (a.s !== s) return;
      const b = document.createElement("button");
      b.className = "gItem" + (i === guide.cur ? " on" : "");
      b.textContent = a.t;
      b.onclick = () => guideShow(i);
      box.appendChild(b);
    });
  }
}
// Pictures (GUIDE_PICS from pictures.json, files in the editor's guide\ folder): the first goes after the article's
// first paragraph, a second one at the end. Click a picture to see it full size; click again (or Esc) to close.
function guidePics(a, body) {
  const pics = (typeof GUIDE_PICS !== "undefined" ? GUIDE_PICS : []).filter(p => p.t === a.t);
  pics.forEach((p, n) => {
    const f = document.createElement("figure"); f.className = "gPic";
    const img = document.createElement("img"); img.src = "guide/" + p.img; img.alt = p.cap || ""; img.loading = "lazy";
    const c = document.createElement("figcaption"); c.textContent = p.cap || "";
    f.append(img, c);
    img.onclick = () => f.classList.toggle("big");
    const first = body.querySelector(":scope > p");
    if (n === 0 && first) first.after(f); else body.appendChild(f);
  });
}
function guideShow(i) {
  guide.cur = i;
  const a = GUIDE_PARTS[i], art = document.querySelector("#guideDlg .gArt");
  const secArts = GUIDE_PARTS.map((x, j) => [x, j]).filter(([x]) => x.s === a.s);
  const pos = secArts.findIndex(([, j]) => j === i);
  const prev = pos > 0 ? secArts[pos - 1] : null, next = pos < secArts.length - 1 ? secArts[pos + 1] : null;
  art.innerHTML = `<div class="gCrumb">${guideEsc(a.s)}</div><h2>${guideEsc(a.t)}</h2><div class="gBody">${a.b}</div>
    <div class="gNav">${prev ? `<button class="gPrev">‹ ${guideEsc(prev[0].t)}</button>` : "<span></span>"}${next ? `<button class="gNext">${guideEsc(next[0].t)} ›</button>` : ""}</div>`;
  if (prev) art.querySelector(".gPrev").onclick = () => guideShow(prev[1]);
  if (next) art.querySelector(".gNext").onclick = () => guideShow(next[1]);
  const r = guideSearch(guide.q);   // the search words lit up in the article
  if (r) {
    const re = new RegExp("(" + r.words.map(w => w.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")).join("|") + ")", "gi");
    const walk = n => {
      for (const c of [...n.childNodes]) {
        if (c.nodeType === 3 && re.test(c.nodeValue)) {
          re.lastIndex = 0;
          const span = document.createElement("span"); span.innerHTML = guideEsc(c.nodeValue).replace(re, "<mark>$1</mark>");
          c.replaceWith(...span.childNodes);
        } else if (c.nodeType === 1) walk(c);
        re.lastIndex = 0;
      }
    };
    walk(art.querySelector(".gBody"));
  }
  guidePics(a, art.querySelector(".gBody"));
  art.scrollTop = 0;
  guideList();
  try { localStorage.setItem("guideArticle", a.s + "|" + a.t); } catch (e) {}
}
function guideOpen() {
  let d = $("guideDlg");
  if (!d) {
    d = document.createElement("dialog"); d.id = "guideDlg";
    d.innerHTML = `<div class="gTop"><h3>📖 Party Edition guide</h3><input class="gSearch" type="search" placeholder="Search the guide (e.g. floor break, skins, music)" spellcheck="false"><button class="gClose" title="Close (Esc)">✕</button></div>
      <div class="gMain"><div class="gList"></div><article class="gArt"></article></div>`;
    document.body.appendChild(d);
    d.querySelector(".gClose").onclick = () => d.close();
    const inp = d.querySelector(".gSearch");
    inp.oninput = () => { guide.q = inp.value; guideList(); };
    inp.onkeydown = e => {
      if (e.key === "Enter") { const r = guideSearch(guide.q); if (r && r.hits.length) guideShow(r.hits[0].i); }
    };
    d.addEventListener("keydown", e => e.stopPropagation());
    d.addEventListener("cancel", e => { const b = d.querySelector(".gPic.big"); if (b) { e.preventDefault(); b.classList.remove("big"); } });   // Esc: close a big picture first   // (the editor's own keys stay quiet while the guide is open)
    let start = 0;
    try {
      const [s, t] = (localStorage.getItem("guideArticle") || "").split("|");
      const j = GUIDE_PARTS.findIndex(a => a.s === s && a.t === t);
      if (j >= 0) start = j;
    } catch (e) {}
    if (GUIDE_PARTS.length) guideShow(start);
  }
  d.showModal();
  d.querySelector(".gSearch").focus();
}
$("guideBtn").onclick = e => { e.currentTarget.blur(); guideOpen(); };
