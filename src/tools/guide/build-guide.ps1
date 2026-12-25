# Puts the editor's Guide into src\editor\index.html (between the GUIDE-DATA-BEGIN / -END lines): the articles in the
# numbered *.js files here (in name order: GUIDE_PARTS.push(...[{s section, t title, k keywords, b body HTML}])), the
# pictures list pictures.json ([{t article title, img file in src\editor\guide\, cap caption}]), then ui.js.
# Also writes the stand-alone guide page build\guide-page\ (index.html + guide\*.jpg) from page-template.html, for the
# claude.ai artifact (republish its files). Edit the articles here, run this, then build.ps1 -Install as usual. (2026-12-16)
$here = $PSScriptRoot
$root = Resolve-Path (Join-Path $here "..\..\..")
$html = Join-Path $root "src\editor\index.html"
$parts = Get-ChildItem $here -Filter "*.js" | Where-Object { $_.Name -match '^\d' } | Sort-Object Name
$data = ($parts | ForEach-Object { [IO.File]::ReadAllText($_.FullName).Trim() }) -join "`n"
$picFile = Join-Path $here "pictures.json"
$pics = if (Test-Path $picFile) { [IO.File]::ReadAllText($picFile).Trim() } else { "[]" }
$exs = [IO.File]::ReadAllText((Join-Path $here "examples.json")).Trim()   # the example stages: {id, name, at (which editor buttons), articles, look, how, note}
$picsJs = "const GUIDE_PICS = $pics;`nconst GUIDE_EXAMPLES = $exs;"
$code = "const GUIDE_PARTS = [];`n$data`n$picsJs`n" + [IO.File]::ReadAllText((Join-Path $here "ui.js")).Trim() + "`n"
$t = [IO.File]::ReadAllText($html)
$a = $t.IndexOf("// GUIDE-DATA-BEGIN"); $e = $t.IndexOf("// GUIDE-DATA-END")
if ($a -lt 0 -or $e -lt $a) { throw "GUIDE-DATA markers not found in index.html" }
$a = $t.IndexOf("`n", $a) + 1
$t = $t.Substring(0, $a) + $code + $t.Substring($e)
[IO.File]::WriteAllText($html, ($t -replace "`r?`n", "`r`n"))
$n = ([regex]::Matches($data, '\{\s*s:\s*"')).Count
$np = ([regex]::Matches($pics, '"img"')).Count
"guide: $n articles from $($parts.Count) files, $np pictures into index.html"

# stand-alone page (artifact)
$out = Join-Path $root "build\guide-page"
New-Item -ItemType Directory -Force "$out\guide" | Out-Null
Get-ChildItem "$out\guide" -File | Remove-Item
$page = [IO.File]::ReadAllText((Join-Path $here "page-template.html")).Replace('/*DATA*/', "$data`n$picsJs")
[IO.File]::WriteAllText("$out\index.html", $page, [Text.UTF8Encoding]::new($false))
$src = Join-Path $root "src\editor\guide"
if (Test-Path $src) { Copy-Item "$src\*.jpg" "$out\guide\" }
"page: $out\index.html (+ $((Get-ChildItem "$out\guide" -File).Count) pictures)"
