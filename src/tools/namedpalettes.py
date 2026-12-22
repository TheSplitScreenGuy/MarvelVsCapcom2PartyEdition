# Named palettes (TheSplitScreenGuy 2026-12-16: "adding maybe 30 tasteful named palettes to each character").
#
# Makes about 30 recoloured skins per character from a library of named colour themes and writes them as
# palette JSON files into <out>\<CH>\<file>.json (the game reads <game>\party_palettes\named\<CH>\, after the
# player's own skins in party_palettes\<CH>\; see docs\named-palettes.md).
#
# How a theme is applied (only the base colour set "LP" is the starting point, base = 0):
#   - palette 0 (the body) is cut into ramps: runs of colours that go from light to dark with a steady hue (the way
#     the game's palettes are laid out). Near-black colours are outlines and stay. Ramps that look like skin
#     (warm hues 0..45, not mixed with reds) stay. The rest are grouped into families by hue (greys together)
#     and ranked by how many pixels use them in a sample of the character's frames.
#   - a theme gives a target colour for family 1, 2, 3 (main, second, accent). Each colour of a family moves to
#     the target's hue and saturation; its lightness is shifted so the family's average lands on the target's
#     while the ramp keeps its light-to-dark order (the shading stays).
#   - small families (< 4% of the costume pixels) beyond the first two keep their colours unless a theme asks.
#   - palettes 1..7: only colours the effect-colour map (src\party\fxdefaults.h) marks as body AND that are equal to
#     a palette-0 colour are changed, the same way; effects (fireballs, beams, flashes) keep the game's colours.
#   - per-character tweaks: OVERRIDES (skin ramps, ramps to keep) and SIGNATURE themes (their own names).
#
#   python namedpalettes.py sheet 00 0C 2A        contact sheets -> dumps\named_palettes\sheet_XX.png
#   python namedpalettes.py families              one sheet with every character's ramps / families (checking)
#   python namedpalettes.py write [<out dir>]     all characters' JSON files (default: dumps\named_palettes\files)
import colorsys, hashlib, json, os, re, sys
from collections import Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mvc2spr

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
DUMP = os.path.join(ROOT, "dumps", "named_palettes")
PER_CHAR = 30
CREATED_BASE = 4102444800000   # 2100-01-01: named palettes sort after anything a player saved ("created" ms)

# Characters whose named palettes are "steady" (no palette shimmer / white flashes, skins.h; TheSplitScreenGuy 2026-12-16).
STEADY = {0x09, 0x2F}   # Iceman, Silver Samurai
# Highlight rule (user 2026-12-21, at Dr. Doom: "make this a rule for all the palettes from now on"): the shades lighter than
# a colour's main shade each stay at least HL_GAP above the next one down. From 0F on; 00..0E were approved without it.
HL_GAP = 0.08
def HL_RULE(ch): return ch >= 0x0F and not OVERRIDES.get(ch, {}).get("nohlrule")

# Characters that get named palettes: all of them (the Abyss forms 0x18..0x1A since 2026-12-19, TheSplitScreenGuy asked).
CHARS = list(range(0x3B))

# ---------------------------------------------------------------- theme library
# (name, main, second, accent). Colours are the target AVERAGE of a family (its mid tone), not its highlight.
THEMES = [
    ("Midnight Navy",   "#24305e", "#b4b8c4", "#c9a23a"),
    ("Ember Forge",     "#8c2c14", "#34302e", "#e8a030"),
    ("Jade Temple",     "#2e7a5c", "#d8c89c", "#a8322a"),
    ("Arctic Frost",    "#c4dcea", "#4e82ac", "#2a3a5a"),
    ("Desert Dune",     "#bc9864", "#6a4a2c", "#2e6a6a"),
    ("Royal Velvet",    "#5a2c7a", "#d2ae42", "#e0d8c8"),
    ("Obsidian",        "#2c2c34", "#7a1c1c", "#a0a0aa"),
    ("Cherry Blossom",  "#e8a4b8", "#6a3a4c", "#f4ece4"),
    ("Copper Patina",   "#4a9484", "#b0683a", "#2c3a3a"),
    ("Storm Cloud",     "#68707e", "#d0d4dc", "#e2be40"),
    ("Wildfire",        "#d8561c", "#ecc030", "#2c1c1a"),
    ("Deep Sea",        "#1c4a6c", "#3a9c9c", "#dce4dc"),
    ("Forest Ranger",   "#3c5a2c", "#8a6a3c", "#d4c48c"),
    ("Bone and Ash",    "#d0c8b4", "#4c4c4c", "#8a2222"),
    ("Sunset Strip",    "#e0744a", "#6a2c5c", "#f0cc6c"),
    ("Neon Night",      "#2c1e4c", "#2cc8b0", "#e04496"),
    ("Rust Belt",       "#8a4c2c", "#4c4c54", "#c0a070"),
    ("Lavender Haze",   "#a48ec4", "#ece4ec", "#4c3c6c"),
    ("Golden Hour",     "#d4a040", "#7a3c1c", "#f8ecc0"),
    ("Glacier",         "#9cc8dc", "#eaf2f8", "#2c5070"),
    ("Crimson Guard",   "#9a1c2c", "#e2dccc", "#2c2c34"),
    ("Olive Drab",      "#5c6234", "#3a3a2a", "#b0a070"),
    ("Moonstone",       "#bcc0cc", "#4c5a80", "#dce4f8"),
    ("Volcanic",        "#2c2424", "#dc4414", "#eca024"),
    ("Seafoam",         "#7cc4ac", "#ecece0", "#2c6a7a"),
    ("Plum Wine",       "#6a2242", "#bc8a9a", "#2c1c2c"),
    ("Steel Blue",      "#4c6a8a", "#bcc4cc", "#1c2c3c"),
    ("Autumn Leaf",     "#ac522c", "#d4a040", "#4c3222"),
    ("Ghost",           "#e2e2e8", "#9ca4b4", "#6080a0"),
    ("Shadow Ops",      "#34383e", "#5c6a52", "#bcbcac"),
    ("Pharaoh Gold",    "#cca432", "#1e3c8a", "#ece4cc"),
    ("Ivory Silk",      "#e8e0cc", "#bc9c7c", "#6a4c3c"),
    ("Coral Reef",      "#e07062", "#2e9ca4", "#ecdcbc"),
    ("Tundra",          "#8a9a9a", "#dcdcd4", "#4c5a5a"),
    ("Mint Chip",       "#9cd4b4", "#4c3222", "#f0f0ec"),
    ("Thunderhead",     "#3c3c5c", "#dccc4c", "#8a8aa0"),
    ("Burgundy",        "#6a1c26", "#c0a062", "#2c1c1c"),
    ("Peacock",         "#1c6a7a", "#3c2c7a", "#cca042"),
    ("Sandstone",       "#cca47c", "#8a5c3c", "#4c6a8a"),
    ("Cobalt",          "#2452a0", "#dcdce4", "#dca024"),
    ("Emerald",         "#2a8a4c", "#dccc8c", "#1c2c2c"),
    ("Rosewood",        "#8a4c4c", "#d4ac9c", "#3c2c2c"),
    ("Rose Quartz",     "#c8909c", "#e8dcd8", "#6a4a5a"),
    ("Silver Age",      "#a0a4b0", "#3c52a0", "#cc4040"),
    ("Film Noir",       "#3a3a3e", "#d8d8d8", "#7c7c80"),
    ("Gunmetal",        "#545a62", "#2c2e34", "#c8a050"),
    ("Aurora",          "#3cac8c", "#6442a0", "#e0f0f0"),
    ("Terracotta",      "#bc6842", "#e4d4b4", "#4c6a4c"),
    ("Hunter Green",    "#2c4c32", "#c0a070", "#6a2222"),
    ("Champagne",       "#dccca4", "#8a7252", "#f4ece0"),
    ("Twilight",        "#4c3c7a", "#dc8a6a", "#2c2242"),
    ("Wasteland",       "#8a7a5a", "#5c3c2c", "#a0a090"),
    ("Infrared",        "#bc1c1c", "#24242a", "#ececec"),
    ("Ultraviolet",     "#5224a0", "#bca0ec", "#1c1432"),
    ("Dusk Rose",       "#a86a78", "#3c2c3c", "#e8d0c0"),
    ("Charcoal",        "#4c4c50", "#dc7a2c", "#8a8a90"),
    ("Blueprint",       "#2c5ca0", "#e4ecf4", "#7ca4cc"),
    ("Sakura Night",    "#2c2444", "#e8a8c0", "#bcb4cc"),
    ("Honeycomb",       "#dcac2c", "#3c2c1c", "#f4e4a4"),
    ("Slate",           "#5a6470", "#a8b0b8", "#c87850"),
]

# Signature themes per character: their own names (shown first in the character's list).
SIGNATURE = {
    0x00: [("Wanderer",       "#7a6a52", "#3c4a6a"),   # travel-worn gi, dark headband
           ("Dojo Midnight",  "#2a2e48", "#c8c0a8"),
           ("Satsui Shadow",  "#3a2a2e", "#5a1a2a")],
    0x02: [("Red Alert",      "#c81e1e", "#f0e0a0"),   # strong camo colours (user 2026-12-21: "a bright red or a bright blue")
           ("Air Force Blue", "#1e5ad2", "#f0e0a0"),
           ("Electric Cyan",  "#14b4d2", "#f0e0a0"),
           ("Toxic Green",    "#46c81e", "#f0e0a0"),
           ("Hot Magenta",    "#d21e8c", "#f0e0a0"),
           ("Taxi Yellow",    "#e6b414", "#f0e0a0")],
    0x0C: [("Night Patrol",   "#2a2a38", "#7a2430", "#b8bcc8"),
           ("Stealth Suit",   "#2c3440", "#58e0e0", "#dce4ec"),
           ("Web Weaver",     "#e4e4ea", "#24242c", "#a01c22")],
    0x2A: [("Weather Witch",  "#2a2a3a", "#c8a040"),
           ("Desert Wind",    "#c8a070", "#8a4a2a"),
           ("Lightning Rod",  "#e8e0b0", "#4a6ab0")],
}

# Per-character fixes: "skin": palette-0 ramps (first colour index) that are skin; "keep": ramps never touched;
# "notskin": ramps that look like skin but are costume.
OVERRIDES = {
    # Psylocke (TheSplitScreenGuy 2026-12-21): colour 3 is the suit's bright highlight (its hue is a bit off the main blue, so it
    # was a family of its own and stayed blue); 8..11 are her (very yellow) skin: themed, but kept a skin tone
    # 12, 13: her hair's highlights (purple on black hair): a mid-tone colour, never white (user 2026-12-21)
    0x08: {"join": {3: 4}, "skintone": [8, 9, 10, 11], "hair": [12, 13],
           # her own yellow skin in these (user 2026-12-21: "have her original yellow skin be used in more of the palettes")
           "ownskin": ["Deep Sea", "Midnight Navy", "Film Noir", "Volcanic", "Hunter Green", "Plum Wine"],
           # main colour darker (lightness cap) so its highlight and shadows stay apart (user 2026-12-21: Ivory Silk too flat)
           "mainmaxL": {"Ivory Silk": 0.62}, "mainspread": {"Ivory Silk": 1.6}},
    # Ryu (user 2026-12-21): his hair (6, 8) was one family with the gloves / headband (14, 15), so it went white / blond /
    # lilac; Capcom keeps it dark in every set: its own family, a dark shade of the theme colour
    0x00: {"split": [[6, 8]], "darkhair": [6, 8]},
    # Guile (user 2026-12-21): his blond hair (15) went pink / lavender / white: a natural hair colour; light themes washed
    # the camo out (its light patches white): main colour lightness capped
    0x02: {"naturalhair": [15], "mainmaxL": {"*": 0.6}, "maintop": 0.84, "strongtop": 0.22},
    # Morrigan (user 2026-12-21: "add a couple of different skin tones"): her skin (3, 4, 13, 14) in these palettes
    # 9: the tights' dark pattern / back-leg shade (Capcom: always a dark shade of the tights), not an accent (user 2026-12-21)
    # 5..8 also draw her face outline / shading: the tights at most mid-light (pale themes: the outline melted into her hair)
    0x03: {"join": {9: 5}, "satcap": 1.15, "mainmaxL": {"*": 0.58}, "skinset": {"idx": [3, 4, 13, 14], "tones": {"Golden Hour": "#c8925e", "Ember Forge": "#8c5434", "Autumn Leaf": "#a86c44",
                                                         "Midnight Navy": "#6e4430", "Copper Patina": "#b4805a", "Infrared": "#d8a47c"}}},
    # Anakaris: 1 is the dark brown outline of the whole sprite (it was in the gold family: pale themes lost the edges)
    0x04: {"keep": [1]},
    # Cyclops (user 2026-12-21: "fix the white hair ones"): his brown hair is the trim's two darkest shades (9, 10);
    # when the trim goes white / grey the hair stays the game's brown.
    # The costume's 3 shades (user 2026-12-21): 1 is the highlight (a lighter cyan in the game, darker in HLS), 2-3 the
    # main blue, 4-5 the shadows: 1 is made a step lighter than 2, and pale costumes are capped to leave room for it.
    0x06: {"palehair": [9, 10], "highlight": [1], "mainmaxL": {"*": 0.8}},
    # Wolverine: the blue is one ramp 8 (darkest) .. 11 (highlight), split in two by hue (navy / cyan): one family again
    # The yellow (user 2026-12-21): 3 pale highlight, 4 main, 5 a deeper shadow yellow (same HLS lightness as 4, other hue),
    # 6 the muscle lines: 5 and 6 keep how much darker they look than 4.
    # 15 (dark brown, fixed) outlines the yellow: it follows 6 (user: a brown line by the black on Coral Reef's legs).
    0x07: {"join": {10: 8, 11: 8}, "lumasteps": [5, 6, 8, 9], "outline": {15: 6}, "minL": {8: 0.16}, "coolshadow": {8: 70, 9: 20},
           "edgeskin": {14: 4}},
    # (8, 9: the blue's shadows; 8 edges the black on his legs. 14: the skin's darkest (arm hair) also dots the yellow's
    # edge by the black: brown dots on Coral Reef's thighs, user wants a darker purple there.)
    # Iceman (user 2026-12-21: "make the body one color ramp"): his ice body is one ramp, 1-2 white shine, 3..10 blue,
    # 11..13 pale mint shine; the shine was a grey family of its own and took the theme's 2nd colour (two-tone bodies)
    0x09: {"join": {1: 3, 2: 3, 11: 3, 12: 3, 13: 3}},
    # Rogue (user 2026-12-21): two colours as in her 6 built-ins: the bodysuit 7..11 (white or yellow; 7-8 its pale shine
    # split off by hue: patchy suits) and the jacket 12..14. 15: the X-Men belt, a strong shade of the jacket colour.
    # 2: her face / hair highlight (kept in the built-ins; as a family it took the theme's 3rd colour: dark faces)
    0x0A: {"join": {7: 9, 8: 9}, "accent": {15: 1}, "keep": [2],
           # 1: the white shine dot on her chest (also her hair's white streak): a light shade of the suit colour (user 2026-12-21)
           "shine": {1: 0}},
    # Captain America (user 2026-12-21): 7 (purple) is the blue's dark outline; too few pixels to be themed on its own, it
    # stayed purple (purple dots on every palette): a darker shade of the main colour, following 6 (as "outline": a join
    # would widen the blue's range and squeeze its shades together)
    # 1: white of his eyes (user 2026-12-21: "eyes are not white"), also the star / helmet A: kept white (near-white in all
    # 6 built-ins); 2, the star's shading, a light shade of the theme's 3rd colour (as Capcom's light tints)
    # 3: the blue's highlight, a step above the main shade 4 (user 2026-12-21: Mint Chip's highlight too near the main colour)
    0x0B: {"outline": {7: 6}, "keep": [1], "shine": {2: 2}, "highlight": [3], "mainmaxL": {"*": 0.8},
           "lumasteps": [5, 6]},   # (5, 6 below the main shade with a 0.08 gap: 4 and 5 came out the same)
    # Spider-Man (user 2026-12-21: web lines): the red 1 (orange, main) .. 6 all have HLS lightness 0.5; the darker steps
    # (web lines 2-3, shadows 4-6) are hue shifts toward red: flat in the named palettes. Keep how much darker they look.
    # The blue 7 (highlight) .. 11 the same way (user 2026-12-21: Rose Quartz / Twilight / Blueprint white parts flat).
    0x0C: {"lumasteps": [2, 3, 4, 5, 6, 8, 9, 10, 11]},
    # Hulk (user 2026-12-21): 1 is the skin's highlight (yellower green): too near the main shade 2 on dark themes and another
    # hue on warm ones (Wildfire, Golden Hour): the main colour's hue, a step lighter
    # 6: his outline (dark in all 6 built-ins, lightness 0.13..0.2; light on pale themes: Mint Chip): at most 0.2 (user 2026-12-21)
    0x0D: {"highlight": [1], "mainmaxL": {"*": 0.8}, "idxmaxL": {6: 0.2}},
    # Venom (user 2026-12-21): 6 his outline (dark in all built-ins): at most 0.2 as Hulk's; 1 the highlight, a step above
    # shade 2 (it was 0..0.04 lighter: not distinct)
    0x0E: {"idxmaxL": {6: 0.2}, "highlight": [1], "hlref": 2, "mainmaxL": {"*": 0.7}},
    # Dr. Doom (user 2026-12-21): 15 the inside of his cloak (a dark shade of the cloak in all built-ins; it took the theme's 3rd
    # colour): follows the cloak's darkest shade 14
    # 7..10 the gold belt / pouch: the theme's 3rd colour (user 2026-12-21; 15 kept out of the families so the belt gets it)
    # 10: the belt's dark outline (lightness 0.23 in all built-ins; light on pale themes: Mint Chip): at most 0.25 (user 2026-12-21)
    0x0F: {"outline": {15: 14}, "keep": [15], "idxmaxL": {10: 0.25}},
    # Tron Bonne (user 2026-12-21): 6 the mech's outline (with 15 a grey family: it took the theme's 3rd colour, light /
    # coloured outlines): follows the body's 5; 15 dark grey kept. Tron herself (palette 1): 1-4 gloves / hairpins / pink
    # parts = the theme's 3rd colour, 10-11 her jacket = a soft version of the 2nd
    # 1: the mech's highlight: the body colour's hue, a step lighter (user 2026-12-21: drifted to another hue / white)
    # 7, 8: the fist's highlights (and the lamp; Capcom changes them with the fist): the fist's colour (user 2026-12-21: Twilight)
    0x10: {"outline": {6: 5}, "keep": [15], "highlight": [1], "join": {7: 9, 8: 9},
           "idxmaxL": {6: 0.22, 11: 0.27},   # (the mech's / fist's outlines stay dark: user 2026-12-21)
           "mainmaxL": {"*": 0.62}, "subpal": {1: [[[1, 2, 3, 4], 2, False], [[10, 11], 1, True]]}},
    # Jill: 12 her outline (dark in all built-ins, about 0.13): at most 0.2 (user wants strong outlines: Hulk, Venom, Doom, Tron)
    # 11 the edge shade under the outline (about 0.2-0.27 in the built-ins; 0.47 on Ivory Silk: user 2026-12-21): at most 0.3
    # hlgaps: her shirt (7 and the lighter 8, 6) a clear step above 9, the main shade that also draws the shirt's lines (user 2026-12-21: Bone and Ash)
    0x11: {"idxmaxL": {12: 0.2, 11: 0.3}, "hlgaps": {7: 0.16},
           "between": {8: [9, 10]}},   # (8: the dark mark on her shirt, "stays dark": between the shades 9 and 10, user 2026-12-21)
    # Hayato: 12 his black outline (0.07 in all built-ins; up to 0.33 on pale palettes): at most 0.15 (strong outlines, user 2026-12-21)
    # subpal: his sword (palettes 1 and 2, colours 9-15; the same cyan in every built-in) a bright glow of the second colour (user 2026-12-21)
    0x12: {"idxmaxL": {12: 0.15}, "subpal": {1: [[list(range(9, 16)), 1, "glow"]], 2: [[list(range(9, 16)), 1, "glow"]]}},
    # Ruby Heart: coat, hat and trousers 8-13 one ramp (as in every built-in; 13 had been grouped with the white shirt 7), shirt 7 stays white
    # hlgaps: the light patches on her trousers (12) a clear step above their main shade 13 (user 2026-12-21: Coral Reef)
    0x13: {"join": {8: 12, 9: 12, 10: 12, 11: 12, 13: 12}, "keep": [7], "hlgaps": {12: 0.16}},
    # SonSon: 15 her outline (0.13-0.2 in the built-ins, up to 0.5 on pale palettes) and 14 the shade above it stay dark (strong outlines)
    # 13 her face outline (also hair / outfit edges; 0.27-0.40 in the built-ins): at most 0.33, 14 under it 0.27 (user 2026-12-21: Mint Chip, Seafoam, Champagne)
    0x14: {"idxmaxL": {15: 0.2, 14: 0.27, 13: 0.33}, "warmline": {13: [4, 0.5]}},
    # Amingo: 9 the body's outline (0.07-0.17 in the built-ins, up to 0.67 on pale palettes) and 8 its line work stay dark (strong outlines)
    0x15: {"idxmaxL": {9: 0.2, 8: 0.45}},
    # Marrow: 2 her bones stay bone (near the same in every built-in); 13 the suit's outline and 12 above it stay dark (strong outlines)
    # 15 the yellow trim: a bright line of the second colour; skin 3-6 in six palettes another tone (user 2026-12-21)
    0x16: {"keep": [2], "idxmaxL": {13: 0.2, 12: 0.3}, "subpal": {0: [[[15], 1, "glow"]]},
           "skinset": {"idx": [3, 4, 5, 6], "tones": {"Hunter Green": "#8c5434", "Pharaoh Gold": "#6e4430", "Royal Velvet": "#a86c44",
                                                  "Wildfire": "#c8925e", "Shadow Ops": "#b4805a", "Peacock": "#7a4a32"}}},
    # Cable: 12 the grey of his metal arm / gun / hair stays grey (it had been themed: red guns); 4 the suit's outline, 3 above it
    # and 10 the harness / boots' dark edge stay dark (strong outlines; cyan outlines on Glacier / Arctic Frost)
    # warm: the harness 7-10 also shades his face (white marks on Crimson Guard / Glacier: user 2026-12-21): gold / orange / brown
    0x17: {"keep": [12], "idxmaxL": {4: 0.15, 3: 0.32, 10: 0.35}, "warm": [7, 8, 9, 10],
           "vivid": {7: 8}},   # (7 the boots' / harness highlight: a vivid version of the harness colour, user 2026-12-21)
    # Abyss 1: the horn's highlight 12 joins its ramp 13-15 (it stayed mint green inside every horn); the horn always glows
    # (a bright version of the third colour; user 2026-12-21)
    # Chun-Li: 8 is the dress's light shade (it changes with the dress in every built-in); white 1, cream 2, gold trim 14 and
    # her brown tights 15 stay (they had been one family: tights, boots and trim recoloured together)
    # tights 5, 6, 7, 15 (also her hair / skin edges): a skin tone from the second colour; gold trim 14 a vivid third colour; skin 3-4 another tone in six palettes (user 2026-12-21)
    0x1B: {"join": {8: 10}, "keep": [1, 2, 14, 15], "subpal": {0: [[[5, 6, 7, 15], 1, "skin"], [[14], 2, "glow"]]}, "glowhue": True, "blendto": {4: [5, 0.6]}, "mainvivid": 0.8,   # (4: thigh shine + arm shadow, mostly the tights' light shade)
           "skinset": {"idx": [3, 4], "tones": {"Pharaoh Gold": "#8c5434", "Royal Velvet": "#6e4430", "Jade Temple": "#a86c44",
                                               "Terracotta": "#b4805a", "Midnight Navy": "#7a4a32", "Ivory Silk": "#e8b890"}},
           # A2's (and A1's) darker skin + its matching tights, each a little different (hue, lightness, saturation shift) (user 2026-12-21)
           "skinfrom": {"set": 5, "idx": [2, 3, 4, 5, 6, 7, 15], "tones": {"Ember Forge": [12, 0, 0], "Hunter Green": [20, 0.04, -0.05],
                                                                    "Deep Sea": [0, -0.04, 0], "Rose Quartz": [-8, 0.06, 0.05],
                                                                    "Thunderhead": [8, 0.02, 0, 4], "Coral Reef": [-10, -0.03, 0.05, 4]}}},   # (these two: A1's skin + olive tights)
    # Mega Man: light blue 2-4 and dark blue 5-8 are two colours (every built-in has two tones), not one ramp
    0x1C: {"split": [[2, 3, 4]]},
    # Roll: her hair 2-3 is its own colour (it changes apart from the red dress in the built-ins); 12 is skin shading (kept)
    0x1D: {"split": [[2, 3]], "keep": [12], "subpal": {0: [[[13, 14], 2, ""]]}},   # (ribbon 13-14: the third colour)
    # Akuma: the gi's darkest shades 12-13 are its outline: kept dark on pale gis (the game's white gi has them at 0.33-0.4)
    # skins like the built-ins, shifted a little: LK's grey (set 1), A2's yellow (set 5) (user 2026-12-21)
    0x1E: {"idxmaxL": {13: 0.22, 12: 0.35}, "skinfrom": {"set": 1, "idx": [2, 3, 4, 5, 6], "tones": {"Shadow Ops": [0, -0.03, 0, 1], "Storm Cloud": [10, 0.03, 0.05, 1],
           "Deep Sea": [0, 0, 0, 5], "Twilight": [-8, 0.03, 0, 5], "Cobalt": [12, -0.04, 0, 5]}}},
    # B.B. Hood: 1 is the outline (kept); hair 3 its own colour; the apron 2, 10, 11 stays a light tint (as in every built-in)
    0x1F: {"keep": [1], "split": [[3]], "subpal": {0: [[[2, 10, 11], 1, "soft"], [[3], 2, "soft"]]},   # (hair: a light tint of the third colour)
           # basket 6-8 shares its shades with her skin 4-8: the built-ins' redder / darker sets, shifted a little (user 2026-12-21)
           "skinfrom": {"set": 2, "idx": [4, 5, 6, 7, 8], "tones": {"Plum Wine": [0, 0, 0, 2], "Twilight": [-10, 0.03, 0, 2], "Emerald": [0, 0, 0, 3],
                        "Steel Blue": [8, -0.03, 0, 3], "Deep Sea": [0, 0, 0, 5], "Film Noir": [10, -0.03, 0, 5], "Forest Ranger": [0, 0, 0, 4], "Silver Age": [-8, 0.03, 0, 4]}}},
    # Felicia: hair 10-13 is one ramp (blue + purple shading; every built-in recolours it as one); 6 is the fur's white, not skin
    # darker skins: A2's (set 5) on four, LK's tan (set 1) on two, each shifted a little (user 2026-12-21)
    0x20: {"join": {12: 11, 13: 11}, "notskin": [6], "skinfrom": {"set": 5, "idx": [3, 4, 5], "tones": {"Peacock": [0, 0, 0], "Crimson Guard": [10, 0.03, 0],
           "Ultraviolet": [-6, -0.03, 0], "Emerald": [5, 0.05, -0.05], "Deep Sea": [0, 0, 0, 1], "Glacier": [-8, -0.02, 0, 1]}}},
    # Charlie: 15 is the outline (the darkest green), not a colour of its own; it and 14 stay dark
    # 7-8 are also his hair's light + its shading (vest 8-10): stay light, as in every built-in (dark hair outlines: user 2026-12-21);
    # skins like A1 (set 4) and HP / A2 (sets 2, 5), each shifted a little (user 2026-12-21)
    0x21: {"join": {15: 11}, "idxmaxL": {15: 0.1, 14: 0.2}, "idxminL": {7: 0.85, 8: 0.6},
           "skinfrom": {"set": 4, "idx": [2, 3, 4, 5, 6], "tones": {"Emerald": [0, 0, 0], "Desert Dune": [10, 0.04, -0.05], "Crimson Guard": [-6, -0.03, 0],
                        "Blueprint": [0, 0, 0, 2], "Shadow Ops": [8, -0.03, 0, 2], "Peacock": [0, 0, 0, 5]}}},
    # Sakura: 15 is the skirt's darkest shade + outline (it was grouped with the white blouse): stays dark; the blouse 10-12
    # stays a light tint, as in every built-in
    0x22: {"join": {15: 13}, "idxmaxL": {15: 0.15}, "subpal": {0: [[[10, 11, 12], 1, "tint"]]}, "darkerof": {12: [10, 0.25]},   # (blouse: a light colour, not white; its outline 12 the blouse colour a little darker: user 2026-12-21)
           # skin 1-5: the built-ins have a tanner skin (LK / HP / A1) and a paler one (HK): rule, user 2026-12-21
           "skinfrom": {"set": 1, "idx": [1, 2, 3, 4, 5], "tones": {"Deep Sea": [0, 0, 0], "Emerald": [6, -0.05, 0], "Crimson Guard": [5, -0.07, -0.15],
                        "Cobalt": [6, -0.11, -0.15], "Ultraviolet": [0, 0, 0, 3], "Sakura Night": [6, 0.03, -0.1, 3],
                        "Hunter Green": [4, -0.2, -0.15], "Steel Blue": [8, -0.24, -0.2], "Coral Reef": [0, -0.17, -0.1]}}},   # (three darker: user 2026-12-21)
    # Dan: 14-15 his wristbands (purple / yellow in the built-ins), not skin: the third colour; the gi's darkest 12-13 stay
    # darkish on pale gis; skins: LK / A1's tanner one (set 1) and darker, shifted (rule: built-ins vary skin)
    0x23: {"notskin": [14, 15], "keep": [7], "subpal": {0: [[[14, 15], 2, ""], [[8], 1, "skin"]]},   # (hair 8: a natural hair tone, brown / red as the built-ins; 7 its white shine) "idxmaxL": {13: 0.38, 12: 0.52},
           "skinfrom": {"set": 1, "idx": [2, 3, 4, 5, 6], "tones": {"Cobalt": [0, 0, 0], "Hunter Green": [6, 0.03, -0.05], "Crimson Guard": [-4, -0.04, 0],
                        "Pharaoh Gold": [4, -0.16, -0.1], "Midnight Navy": [8, -0.18, -0.05]}}},
    # Cammy: her boots are the skin ramp's dark end (5-7), so boots + skin come from the built-ins together, shifted a little:
    # HP's black boots (set 2), A1's maroon boots (set 4), A2's dark skin + boots (set 5) (rule: built-ins vary skin)
    0x24: {"skinfrom": {"set": 2, "idx": [2, 3, 4, 5, 6, 7], "tones": {"Film Noir": [0, 0, 0], "Steel Blue": [10, 0.03, 0], "Jade Temple": [-8, 0, 0.05],
                        "Royal Velvet": [0, 0, 0, 4], "Rose Quartz": [-8, 0.03, 0, 4], "Obsidian": [0, 0, 0, 5], "Peacock": [10, 0.04, 0, 5], "Wildfire": [-6, -0.02, 0, 5]}}},
    # Dhalsim: skulls 13-15 stay light (a soft tint, as in every built-in); skins from his built-ins (LK white, HP orange, HK lavender,
    # A1 dark brown, A2 grey), each shifted a little, on clothes that contrast with them (rule: built-ins vary skin)
    0x25: {"subpal": {0: [[[13, 14, 15], 1, "soft"]]}, "skinfrom": {"set": 1, "idx": [2, 3, 4, 5, 6], "tones": {"Plum Wine": [0, 0, 0], "Wildfire": [20, -0.04, 0.05],
                        "Burgundy": [0, 0, 0, 2], "Autumn Leaf": [0, 0, 0, 3], "Ivory Silk": [-12, 0.04, 0, 3], "Charcoal": [0, 0, 0, 4], "Pharaoh Gold": [8, 0.03, 0, 4],
                        "Coral Reef": [0, 0, 0, 5], "Peacock": [30, 0, 0.1, 5]}}},
    # M. Bison: 1 is an outline (kept); the cape's 10-11 stay dark as in every built-in; skins from his built-ins (lighter / A2's
    # darker), shifted a little (rule: built-ins vary skin)
    0x26: {"keep": [1], "idxmaxL": {11: 0.28, 10: 0.45}, "skinfrom": {"set": 3, "idx": [12, 13, 14, 15], "tones": {"Lavender Haze": [0, 0, 0], "Arctic Frost": [-8, 0.02, 0],
                        "Emerald": [0, 0, 0, 5], "Cobalt": [8, -0.04, 0, 5], "Autumn Leaf": [-6, -0.06, 0, 5], "Deep Sea": [0, 0, 0, 1]}}},
    # Ken: the gi's darkest 12-13 stay darkish on pale gis (as Dan); skins from his built-ins (A1's dark, HP's tan), shifted a little
    0x27: {"idxmaxL": {13: 0.38, 12: 0.52}, "skinfrom": {"set": 4, "idx": [2, 3, 4, 5, 6], "tones": {"Ivory Silk": [0, 0, 0], "Deep Sea": [8, 0.04, -0.05], "Jade Temple": [8, 0.03, -0.15],
                        "Royal Velvet": [0, -0.12, -0.1, 2], "Glacier": [6, -0.1, -0.25, 2], "Infrared": [0, -0.14, -0.1, 2]}}},
    # Gambit: 15 is his black body suit + outline (it took a theme colour: white pants): kept; the suit's shading 13-14 stays dark
    0x28: {"keep": [15], "idxmaxL": {13: 0.3, 14: 0.2}, "subpal": {0: [[[8, 9], 2, "vivid"]]}},   # (hair + chest 8-9: always a strong colour, as the built-ins)
    # Storm: skin 12-15 the same in every built-in; other tones anyway (user 2026-12-21), lighter on dark suits, deeper on light ones and on brown suits
    0x2A: {"skinfrom": {"set": 0, "scale": True, "idx": [12, 13, 14, 15], "tones": {"Midnight Navy": [4, 0.3, -0.05], "Ultraviolet": [6, 0.4, -0.1], "Forest Ranger": [2, 0.22, 0],
                        "Neon Night": [0, 0.15, 0.05], "Lightning Rod": [-4, -0.3, -0.1], "Moonstone": [-6, -0.35, -0.15], "Mint Chip": [-8, -0.25, 0],
                        "Rust Belt": [-4, -0.4, -0.15], "Terracotta": [-6, -0.38, -0.1], "Steel Blue": [6, 0.32, -0.05]}}},
    # Sabretooth: 12 is the dark suit's light shade (shoulder pad / glove; changes in every built-in), not skin: joins 13-14
    0x2B: {"notskin": [12], "join": {12: 13},   # skins: LK / A1's paler face (set 1) and deeper ones (rule: built-ins vary skin)
           "skinfrom": {"set": 0, "scale": True, "idx": [3, 4, 5], "tones": {"Cobalt": [0, 0, 0, 1], "Peacock": [-6, 0.04, 0, 1], "Olive Drab": [4, -0.03, 0, 1],
                        "Ghost": [-4, -0.3, -0.25], "Tundra": [-6, -0.38, -0.3], "Glacier": [-2, -0.25, -0.2], "Ivory Silk": [-6, -0.45, -0.3], "Crimson Guard": [-4, -0.35, -0.3]}}},
    # Magneto: the boots / belt 14-15 stay dark (every built-in has them dark: white boots on pale themes)
    0x2C: {"idxmaxL": {15: 0.3, 14: 0.45}},
    # Shuma-Gorath: 8 the dark ring marks on the tentacles (dark in every built-in; it took the 2nd colour: white / orange dots) stays dark;
    # the eye''s iris 9-11 changes in every built-in (too small a family to get a colour): a strong 2nd colour
    0x2D: {"idxmaxL": {8: 0.18}, "subpal": {0: [[[9, 10, 11], 1, "vivid"]]}, "samerow": {1: list(range(1, 9))}},   # (palette 1's colours 1-8 = palette 0's, as in every built-in: user 2026-12-21)
    # War Machine: 8 the armour's panel lines (near black in every built-in) and 7 its dark plating stay dark (mech outlines strong: user rule)
    0x2E: {"idxmaxL": {8: 0.1, 7: 0.32, 6: 0.42}},
    # Silver Samurai: the armour 7-15 is one ramp in every built-in (10 / 14 / 15 had made a second colour: striped plates); its darkest
    # shade stays dark; face 2-4 from his built-ins (HK / A2''s warmer, A1''s red) (rule: built-ins vary skin)
    0x2F: {"join": {10: 9, 14: 13, 15: 13}, "idxmaxL": {15: 0.28, 14: 0.36}, "subpal": {0: [[[5, 6], 1, "vivid"]]},   # (scarf: a strong 2nd colour, red / orange in the built-ins)
           "skinfrom": {"set": 3, "idx": [2, 3, 4], "tones": {"Deep Sea": [0, 0, 0], "Midnight Navy": [8, 0, 0], "Olive Drab": [0, 0, 0, 5], "Shadow Ops": [-6, 0.03, 0, 5], "Film Noir": [0, 0, 0, 4]}}},
    # Omega Red: 1 the outline (a family of its own: it could take a theme colour) stays near black
    0x30: {"idxmaxL": {1: 0.12}},
    # Spiral: the fur skirt 15 changes in every built-in (yellow / mint / lilac / white) but as a 4th family got no colour: a light tint of the 3rd
    0x31: {"subpal": {0: [[[15], 2, "tint"]]}, "join": {13: 12}, "idxmaxL": {9: 0.25, 8: 0.55},   # (8: the boot fur, also the skirt fur's outline: below the skirt tint 15, as in every built-in: user 2026-12-21)
          
           "skinfrom": {"set": 0, "scale": True, "idx": [2, 3, 4, 5], "tones": {"Moonstone": [8, -0.45, -0.58], "Ghost": [8, -0.35, -0.52], "Champagne": [8, -0.52, -0.58],
                        "Arctic Frost": [8, -0.28, -0.48], "Seafoam": [8, -0.42, -0.55], "Midnight Navy": [14, -0.12, -0.3], "Hunter Green": [10, -0.2, -0.35], "Sakura Night": [8, -0.08, -0.25]}}},   # (user 2026-12-21: skin tones)   # (9 the outline round her body / legs, dark purple in every built-in: in a family with the light 7 it went light: user 2026-12-21) (13 the body suit's outline / shade: in the purple family it came out lighter than the suit: user 2026-12-21)
    # Colossus: the yellow shirt 12-15 and the red pants / boots 8-11 are two colours in every built-in (they had made one family)
    0x32: {"split": [[12, 13, 14, 15]], "shadeof": {13: [12, 0.88], 14: [12, 0.72], 15: [12, 0.52]}, "shademin": {12: 0.45}},   # (the shirt's shades are hue steps at one lightness in the game: made real light steps, user 2026-12-21: Glacier)
    # Iron Man: 1 his outline and 8 the armour's panel lines stay dark (mech outlines strong: user rule; pale palettes washed out)
    0x33: {"idxmaxL": {1: 0.15, 8: 0.24}},
    # Sentinel: the darkest shades of both armour colours (7, 13; dark in every built-in) are his panel lines: kept dark (mech outlines strong)
    0x34: {"idxmaxL": {7: 0.25, 6: 0.4, 13: 0.2, 12: 0.32}, "subpal": {0: [[[15], 2, "vivid"]]}},   # (15 the arrow on his chest: a strong 3rd colour, user 2026-12-21)
    # Blackheart: his eyes 14-15 change in every built-in (red / green / cyan / yellow) but are too small a family to get a colour: a strong 3rd colour
    0x35: {"subpal": {0: [[[14, 15], 2, "vivid"]]}, "join": {2: 3}},   # (2 the body's highlight: it was grouped with unused colours 10-12 and took another colour: user 2026-12-21, Silver Age)
    # Thanos: 10-11 are the gold armour's light shades (taken as skin: they stayed orange on every palette), one ramp with 12-14
    0x36: {"notskin": [10, 11], "join": {10: 12, 11: 12}, "idxmaxL": {14: 0.35, 13: 0.5, 6: 0.25},
           "skinfrom": {"set": 0, "idx": [7, 8, 9], "tones": {"Cobalt": [0, 0, 0, 3], "Film Noir": [0, 0, 0, 3], "Mint Chip": [0, 0, 0, 3], "Gunmetal": [-12, 0, -0.05], "Shadow Ops": [-12, 0, -0.05], "Honeycomb": [-20, 0.05, -0.08], "Wildfire": [-20, 0.05, -0.08], "Glacier": [10, -0.1, -0.1]}}},   # (face tones: the built-ins have purple and a pinker purple, skin rule)   # (the darkest shades of armour and suit stay darkish: lines on pale palettes)
    # Jin: 11-14 the scarf, gloves and boot trims are a 2nd colour in every built-in (yellow / orange flames on blue), merged with the suit as both are grey in set 0
    0x37: {"split": [[11, 12, 13, 14]], "subpal": {0: [[[15], 2, "vivid"]]},   # (15 the mark on his headband: a strong 3rd colour, user 2026-12-21)
          
           "skinfrom": {"set": 0, "idx": [2, 3, 4, 5], "tones": {"Hunter Green": [0, 0, 0, 3], "Ember Forge": [0, 0, 0, 2], "Peacock": [0, 0, -0.12], "Deep Sea": [0, 0, -0.12], "Glacier": [-4, -0.05, -0.2], "Neon Night": [-4, -0.05, -0.2]}}},   # (skin tones: the built-ins vary, skin rule)
    # Captain Commando: hair 12-14 (also his belt buckle + boot trims) stays blond / gold in every built-in: a natural hair tone, not a theme colour
    0x38: {"darkerof": {1: [2, -0.16]}, "subpal": {0: [[[12, 13, 14], 2, "skin"], [[9], 2, "vivid"]]},   # (1 the suit's highlight: it had the main shade's lightness, so brighter: user 2026-12-21)
             # (9 the visor: a strong 3rd colour, user 2026-12-21)
           # skin 10, 11, 14 and hair 12-13 apart (user 2026-12-21: skin tones + different hair colours); tones [dh, dl, ds]
           "skinfrom": [{"set": 0, "idx": [12, 13], "tones": {"Glacier": [0, -0.42, -0.75], "Ghost": [0, -0.42, -0.75], "Tundra": [0, -0.42, -0.75], "Seafoam": [0, -0.42, -0.75],
                          "Cobalt": [-42, -0.15, -0.1], "Hunter Green": [-42, -0.15, -0.1], "Peacock": [-42, -0.15, -0.1], "Mint Chip": [-42, -0.15, -0.1],
                          "Silver Age": [-25, -0.3, -0.4], "Lavender Haze": [-25, -0.3, -0.4], "Rose Quartz": [-25, -0.3, -0.4],
                          "Gunmetal": [0, 0.28, -0.75], "Shadow Ops": [0, 0.28, -0.75], "Midnight Navy": [0, 0.28, -0.75], "Volcanic": [0, 0.28, -0.75],
                          "Infrared": [0, 0, 0], "Plum Wine": [0, 0, 0], "Ultraviolet": [0, 0, 0], "Crimson Guard": [0, 0, 0]}},
                        {"set": 0, "scale": True, "idx": [10, 11, 14], "tones": {"Hunter Green": [-6, -0.12, -0.15], "Silver Age": [-6, -0.12, -0.15], "Glacier": [-6, -0.12, -0.15],
                          "Cobalt": [-10, -0.28, -0.35], "Peacock": [-10, -0.28, -0.35], "Mint Chip": [-10, -0.28, -0.35],
                          "Ghost": [-12, -0.45, -0.45], "Tundra": [-12, -0.45, -0.45], "Bone and Ash": [-12, -0.45, -0.45], "Seafoam": [-12, -0.45, -0.45]}}]},
    # Wolverine (Bone): the blue 8-11 is one ramp (it made two families: striped); 6 the yellow's darkest shade (fixed: stayed orange); 2 the small red marks: a strong 3rd colour
    0x39: {"vividset": True, "change": [6], "join": {10: 9, 11: 9, 6: 5}, "subpal": {0: [[[2], 2, "vivid"]]},
           "skinfrom": {"set": 0, "scale": True, "idx": [12, 13, 14, 15], "tones": {"Deep Sea": [0, 0, 0, 1], "Ultraviolet": [0, 0, 0, 1], "Obsidian": [0, 0, 0, 5], "Jade Temple": [0, 0, 0, 5],   # [dh, dl, ds]: tanner sets 1 / 5
                        "Neon Night": [-4, -0.16, -0.3], "Midnight Navy": [-4, -0.16, -0.3], "Ghost": [-8, -0.36, -0.55], "Storm Cloud": [-8, -0.36, -0.55], "Cherry Blossom": [-8, -0.36, -0.55], "Rose Quartz": [-8, -0.36, -0.55], "Aurora": [-4, -0.16, -0.3], "Coral Reef": [-4, -0.16, -0.3]}}},   # (skin rule: built-ins vary; saturation well down: the highlight 12 went bright orange, user 2026-12-21)
    # Servbot: his head 6-9 is his face (black eyes 15): kept light on every palette (yellow / pink in the built-ins), so dark themes don't hide the face
    0x3A: {"idxminL": {6: 0.85, 7: 0.62, 8: 0.52, 9: 0.42}},
    0x29: {"notskin": [7, 8, 9, 10, 11, 12], "split": [[12, 13, 14, 15]], "idxmaxL": {11: 0.2, 15: 0.25}, "keep": [3],
           "skinfrom": {"set": 0, "scale": True, "idx": [3, 4, 5, 6], "tones": {"Midnight Navy": [-14, -0.4, -0.55], "Royal Velvet": [-16, -0.5, -0.6], "Mint Chip": [-12, -0.25, -0.5], "Cobalt": [-8, -0.12, -0.45],
                                                  "Olive Drab": [-14, -0.45, -0.5], "Silver Age": [-12, -0.32, -0.5], "Peacock": [-10, -0.18, -0.45]}}},   # (user 2026-12-21: skin tones) (2026-12-21: 3 = the skin's highlight (it was its own family and took theme colours): kept; darkest shades kept dark; boots / belt 12-15 their own colour, apart from the armour as in the built-ins)   # Juggernaut: the orange armour (Capcom even makes it grey), not skin
    # The Abyss forms have one colour set (all 6 the same), so every colour looks "fixed": say what may change.
    0x18: {"change": [1, 2, 3, 4, 5, 6, 8, 9, 10, 12, 13, 14, 15], "notskin": [1], "join": {12: 13}, "subpal": {0: [[[12, 13, 14, 15], 2, "glow"]]}, "glowhue": True},   # (horns: one glowing colour, user 2026-12-21)   # armour, blue trim, green glow
    0x19: {"change": [2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14]},                  # the slime body (white shine kept)
    0x1A: {"change": [1, 2, 3, 4, 5, 6, 7, 8, 12, 13, 14, 15], "idxmaxL": {8: 0.15, 7: 0.25}},                       # red body, green drool (teeth kept); 8 the outline, 7 above it stay dark (user 2026-12-21)
}

# ---------------------------------------------------------------- colour helpers
def to_rgb(v): return (((v >> 8) & 15) / 15.0, ((v >> 4) & 15) / 15.0, (v & 15) / 15.0)
def from_rgb(a, r, g, b):
    q = lambda x: max(0, min(15, int(round(x * 15))))
    return (a & 0xF000) | q(r) << 8 | q(g) << 4 | q(b)
def hls(v):
    r, g, b = to_rgb(v); h, l, s = colorsys.rgb_to_hls(r, g, b); return h * 360, l, s
def chroma(v):
    r, g, b = to_rgb(v); return max(r, g, b) - min(r, g, b)
def hex_hls(hx):
    r, g, b = int(hx[1:3], 16) / 255, int(hx[3:5], 16) / 255, int(hx[5:7], 16) / 255
    h, l, s = colorsys.rgb_to_hls(r, g, b); return h * 360, l, s
def hue_dist(a, b): d = abs(a - b) % 360; return min(d, 360 - d)
def circ_mean(hs, ws):
    import math
    x = sum(math.cos(math.radians(h)) * w for h, w in zip(hs, ws)); y = sum(math.sin(math.radians(h)) * w for h, w in zip(hs, ws))
    return (math.degrees(math.atan2(y, x)) + 360) % 360

# ---------------------------------------------------------------- effect-colour masks
def fx_masks():
    out = {}
    text = open(os.path.join(ROOT, "src", "party", "fxdefaults.h"), encoding="utf-8").read()
    for m in re.finditer(r"\{0x([0-9A-F]{2}), \{([^}]*)\}\}", text):
        out[int(m.group(1), 16)] = [int(x, 16) for x in m.group(2).split(",")]
    user = os.path.join(mvc2spr.GAME, "party_fxcolors.json")
    if os.path.exists(user):
        try:
            for k, v in json.load(open(user)).get("user", {}).items(): out[int(k, 16)] = v
        except Exception: pass
    return out
FX = fx_masks()

# ---------------------------------------------------------------- analysis
_usage = {}
def usage(c):
    """Pixel counts of palette-0 colours over a sample of the character's frames."""
    if c.id in _usage: return _usage[c.id]
    use = Counter(); an = c.anims(); frames = []
    for g, a, steps in an:
        if g in (0, 1, 3, 7, 8, 9, 10, 11, 12, 20, 21): frames.append(steps[0][0])
    for f in frames[::max(1, len(frames) // 24)][:24]:
        buf = c.draw_frame(f, 320, 320, 160, 240)
        use.update(v & 15 for v in buf if v and (v >> 4) == 0)
    _usage[c.id] = use
    return use

def ramps(pal):
    """Cut palette 0 into ramps: list of lists of colour indices (1..15). Outlines (near black) are their own."""
    out = []; cur = []
    prev = None
    for i in range(1, 16):
        v = pal[i]; h, l, s = hls(v); cr = chroma(v)
        if l < 0.1:
            if cur: out.append(cur)
            out.append([i]); cur = []; prev = None; continue
        new = not cur
        if prev is not None:
            ph, pl, pcr = prev
            if l > pl + 0.035: new = True                                    # lightness goes back up
            elif (cr >= 0.2) != (pcr >= 0.2) and not (l > 0.9 or pl > 0.9): new = True   # grey vs colour
            elif cr >= 0.2 and pcr >= 0.2 and hue_dist(h, ph) > 15: new = True
        if new and cur: out.append(cur); cur = []
        cur.append(i); prev = (h, l, cr)
    if cur: out.append(cur)
    return out

def is_skin(pal, r):
    if len(r) < 2: return False
    hs = [hls(pal[i]) for i in r]
    if any(l < 0.1 for h, l, s in hs): return False
    ok = all((5 <= h <= 46 or chroma(pal[i]) < 0.12) for (h, l, s), i in zip(hs, r))
    sat = [i for i in r if chroma(pal[i]) >= 0.15]
    return ok and len(sat) >= 2 and all(6 <= hls(pal[i])[0] <= 40 for i in sat[:-1] or sat)

def fixed_colours(c):
    """Palette-0 colour indices that are the same in all 6 built-in colour sets: Capcom never recolours them
    (skin, eyes, outlines, metal), so the named palettes keep them too."""
    sets = [c.set_palettes(s)[0] for s in range(6)]
    out = set()
    for i in range(1, 16):
        vals = [to_rgb(p[i]) for p in sets]
        if max(max(abs(a - b) for a, b in zip(v, vals[0])) for v in vals) <= 1.5 / 15: out.add(i)
    return out

def analyse(c):
    pal = c.palette(0); use = usage(c); ov = OVERRIDES.get(c.id, {})
    fixed = (fixed_colours(c) | set(ov.get("keep", []))) - set(ov.get("change", []))
    info = []
    for r in ramps(pal):
        # split each ramp into runs of fixed / changing colours
        run = []
        for i in r:
            if run and ((run[-1] in fixed) != (i in fixed)): info.append([run, "keep" if run[-1] in fixed else "fam"]); run = []
            run.append(i)
        if run: info.append([run, "keep" if run[-1] in fixed else "fam"])
    # skin, colour by colour (a warm, not too saturated colour next to another one), then split runs again
    sk = [False] * 16
    for i in range(1, 16):
        h, l, s = hls(pal[i]); cr = chroma(pal[i])
        sk[i] = 6 <= h <= 42 and 0.12 <= cr <= 0.75 and 0.15 <= l <= 0.93
    skin = {i for i in range(1, 16) if sk[i] and ((i > 1 and sk[i - 1]) or (i < 15 and sk[i + 1]))}
    for r in ramps(pal):
        # warm shades at the dark end of a costume ramp (a yellow's shadows) are not skin
        first = next((k for k, i in enumerate(r) if i in skin), None)
        if first and any(chroma(pal[i]) >= 0.2 and hls(pal[i])[1] < 0.85 and i not in skin for i in r[:first]):
            skin -= set(r)
    for i in range(1, 15):   # a pale highlight right before a skin run belongs to it
        h, l, s = hls(pal[i])
        if i + 1 in skin and i not in skin and l >= 0.85 and chroma(pal[i]) <= 0.3: skin.add(i)
    for i in range(2, 16):   # a darker warm shade right after a skin run (Akuma's darkest skin) belongs to it
        if i - 1 in skin and i not in skin and hls(pal[i])[1] < hls(pal[i - 1])[1] and chroma(pal[i]) < 0.6 \
           and hue_dist(hls(pal[i])[0], hls(pal[i - 1])[0]) <= 15: skin.add(i)
    vals = {pal[i] for i in skin}
    skin |= {i for i in range(1, 16) if pal[i] in vals}   # copies of skin colours elsewhere in the palette
    skin = (skin | set(ov.get("skin", []))) - set(ov.get("notskin", []))
    out = []
    for r, kind in info:
        if kind != "fam": out.append([r, kind]); continue
        run = []
        for i in r:
            if run and ((run[-1] in skin) != (i in skin)): out.append([run, "skin" if run[-1] in skin else "fam"]); run = []
            run.append(i)
        if run: out.append([run, "skin" if run[-1] in skin else "fam"])
    info = out
    for e in info:
        if e[1] == "keep" and len(e[0]) == 1 and hls(pal[e[0][0]])[1] < 0.1: e[1] = "line"
    # families: group "fam" ramps by hue (greys together)
    fams = []
    for r, kind in info:
        if kind != "fam": continue
        w = [use[i] + 1 for i in r]
        cr = sum(chroma(pal[i]) * wi for i, wi in zip(r, w)) / sum(w)
        grey = cr < 0.16
        h = circ_mean([hls(pal[i])[0] for i in r], w)
        for f in fams:
            if f["grey"] == grey and (grey or hue_dist(f["h"], h) <= 30):
                f["idx"] += r; f["n"] += sum(use[i] for i in r); break
        else:
            fams.append({"idx": list(r), "grey": grey, "h": h, "n": sum(use[i] for i in r)})
    for grp in ov.get("split", []):   # colours that are their own family (hair grouped with gloves by hue)
        fa = next((f for f in fams if grp[0] in f["idx"]), None)
        if fa and len(fa["idx"]) > len(grp):
            fa["idx"] = [i for i in fa["idx"] if i not in grp]; fa["n"] -= sum(use[i] for i in grp)
            fams.append({"idx": list(grp), "grey": False, "h": circ_mean([hls(pal[i])[0] for i in grp], [use[i] + 1 for i in grp]), "n": sum(use[i] for i in grp)})
    for a, b in ov.get("join", {}).items():   # a colour that belongs to another colour's family
        fa = next((f for f in fams if a in f["idx"]), None); fb = next((f for f in fams if b in f["idx"]), None)
        if fa and fb and fa is not fb:
            fa["idx"].remove(a); fb["idx"].append(a); fa["n"] -= use[a]; fb["n"] += use[a]
            if not fa["idx"]: fams.remove(fa)
    fams.sort(key=lambda f: -f["n"])
    total = sum(f["n"] for f in fams) or 1
    for f in fams:
        f["share"] = f["n"] / total
        w = [use[i] + 1 for i in f["idx"]]
        f["L"] = sum(hls(pal[i])[1] * wi for i, wi in zip(f["idx"], w)) / sum(w)
        f["S"] = sum(hls(pal[i])[2] * wi for i, wi in zip(f["idx"], w)) / sum(w)
        f["lmin"] = min(hls(pal[i])[1] for i in f["idx"]); f["lmax"] = max(hls(pal[i])[1] for i in f["idx"])
    return pal, info, fams

# ---------------------------------------------------------------- applying a theme
def hair_tone(t, main):
    """Hair highlights: the theme colour as a mid tone (the main colour when the theme's is white / grey)."""
    h, l, s = t if t[2] >= 0.2 and 0.12 <= t[1] <= 0.85 else main
    return h, max(0.3, min(0.45, l)), max(0.45, s)
def dark_hair(t, main):
    """Dark hair: the theme colour (the main one when the theme's is white / grey) at lightness 0.16..0.3."""
    h, l, s = t if t[2] >= 0.2 and 0.12 <= t[1] <= 0.85 else main
    return h, max(0.16, min(0.3, l * 0.5)), min(0.6, max(0.3, s))
def natural_hair(t):
    """Light hair whose shadow is the skin's light shades (Guile): always brighter than the skin - a strong blond (hue
    leaning to the theme's when it is a yellow / orange) or platinum for pale / grey themes (user 2026-12-21)."""
    h, l, s = t
    if l >= 0.8 or s < 0.15: return 52, 0.88, 0.7          # platinum
    return (h if 40 <= h <= 58 else 52), 0.74, 1.0          # blond (as Capcom's ff7 / fe0)
def warm_tone(t):
    """Cable's harness (its shades are also his face shading): a warm colour stays mid-light; any other colour goes dark."""
    h, l, s = t
    if 15 <= h <= 50 and s >= 0.25: return h, max(0.42, min(0.58, l)), max(0.6, s)
    return h, min(l, 0.28), min(s, 0.75)   # (any other colour: a dark shade of it, never light: user 2026-12-21)
def skin_tone(t):
    """A theme colour made a skin tone (light / dark kept; hue pulled into 12..40, saturation 0.25..0.55)."""
    h, l, s = t
    if not 12 <= h <= 40: h = 28
    return h, max(0.3, min(0.8, l)), max(0.25, min(0.55, s))

def map_colour(v, f, target, spread=1.0, top=0.96, satcap=99.0):
    th, tl, ts = target
    h, l, s = hls(v)
    if f["grey"]: nh = th; ns = ts * (0.75 + 0.25 * min(1.0, s / 0.15))
    else:
        nh = th + max(-14, min(14, (((h - f["h"] + 180) % 360) - 180) * 0.5))
        ns = min(1.0, ts * min(satcap, s / f["S"] if f["S"] > 0.05 else 1.0))   # (satcap: a much stronger colour of the family stays near the target)
    L0 = f["L"]
    if l <= L0: k = min(spread, (tl - 0.08) / max(1e-3, L0 - f["lmin"])); nl = tl - (L0 - l) * max(0.0, k)
    else: k = min(spread, (top - tl) / max(1e-3, f["lmax"] - L0)); nl = tl + (l - L0) * max(0.0, k)
    nl = max(0.04, min(0.98, nl))
    r, g, b = colorsys.hls_to_rgb((nh % 360) / 360, nl, max(0.0, min(1.0, ns)))
    return from_rgb(v, r, g, b)

_USE = {}
def c_use(c):
    if c.id not in _USE: _USE[c.id] = usage(c)
    return _USE[c.id]

def spread_up(c, f, new0, pal0):
    """The highlight rule: shades lighter (in the game) than the family's main (most used) shade stay HL_GAP apart going up;
    when the main shade is too light to leave room, it and its darker shades move down (keeping their order)."""
    use = c_use(c); idx = [i for i in f["idx"] if new0[i] != pal0[i]]
    if len(idx) < 2: return
    ref = max(idx, key=lambda i: use[i]); L0 = hls(pal0[ref])[1]
    btw = OVERRIDES.get(c.id, {}).get("between", {})   # {i: [a, b]}: shade i sits halfway between a and b (Jill's shirt mark 8)
    ups = sorted((i for i in idx if hls(pal0[i])[1] > L0 + 0.01 and i not in btw), key=lambda i: hls(pal0[i])[1])
    if not ups: return
    def setl(i, l): h, _, s = hls(new0[i]); new0[i] = from_rgb(pal0[i], *colorsys.hls_to_rgb(h / 360, max(0.04, min(0.97, l)), s))
    prev = hls(new0[ref])[1]   # (the top the stack reaches: highlights already above the main shade count too)
    gaps = OVERRIDES.get(c.id, {}).get("hlgaps", {})   # (a bigger step below a given shade: Jill's shirt over its lines)
    for k, i in enumerate(ups): prev = max(hls(new0[i])[1], prev + gaps.get(i, HL_GAP))
    if prev > 0.97:            # no room at the top: everything moves down (highlights merged at white otherwise)
        d = prev - 0.97
        for i in idx: setl(i, hls(new0[i])[1] - d)
    prev = hls(new0[ref])[1]
    for k, i in enumerate(ups):
        l = max(hls(new0[i])[1], prev + gaps.get(i, HL_GAP)); setl(i, l); prev = hls(new0[i])[1]
    for i, (a, b) in btw.items():
        if i in idx: setl(i, (hls(new0[a])[1] + hls(new0[b])[1]) / 2)

def apply(c, analysis, targets, name=""):
    pal0, info, fams = analysis
    pals = c.set_palettes(0)
    new0 = list(pals[0])
    for k, f in enumerate(fams):
        if k >= len(targets) or targets[k] is None: continue
        hair = set(f["idx"]) & set(OVERRIDES.get(c.id, {}).get("hair", []))
        if k >= 2 and f["share"] < 0.04 and not hair and not (set(f["idx"]) & set(OVERRIDES.get(c.id, {}).get("darkhair", []) + OVERRIDES.get(c.id, {}).get("naturalhair", []))): continue
        t = hex_hls(targets[k])
        if set(f["idx"]) & set(OVERRIDES.get(c.id, {}).get("skintone", [])):
            if name in OVERRIDES[c.id].get("ownskin", []): continue   # the game's own skin colours
            t = skin_tone(t)
        if set(f["idx"]) & set(OVERRIDES.get(c.id, {}).get("warm", [])): t = warm_tone(t)
        if hair: t = hair_tone(t, hex_hls(targets[0]))
        dark = set(f["idx"]) & set(OVERRIDES.get(c.id, {}).get("darkhair", []))
        if dark: t = dark_hair(t, hex_hls(targets[0]))
        nat = set(f["idx"]) & set(OVERRIDES.get(c.id, {}).get("naturalhair", []))
        if nat: t = natural_hair(t)
        caps = OVERRIDES.get(c.id, {}).get("mainmaxL", {}); cap = caps.get(name, caps.get("*"))
        if k == 0 and cap: t = (t[0], min(t[1], cap), t[2])
        mv = OVERRIDES.get(c.id, {}).get("mainvivid")   # a vivid main colour (Chun-Li's dress): saturation up, mid lightness; greys stay
        if k == 0 and mv and t[2] >= 0.15: t = (t[0], max(0.3, min(0.6, t[1])), max(t[2], mv))
        sp = OVERRIDES.get(c.id, {}).get("mainspread", {}).get(name, 1.0) if k == 0 else 1.0   # (bigger light / dark steps)
        top = OVERRIDES.get(c.id, {}).get("maintop", 0.96) if k == 0 else 0.96   # (the lightest shade's cap)
        st = OVERRIDES.get(c.id, {}).get("strongtop")   # a strong colour's light shades stay near it (no pastels)
        if k == 0 and st and t[2] >= 0.7: top = min(top, t[1] + st)
        for i in f["idx"]: new0[i] = map_colour(pal0[i], f, t, sp, max(top, t[1] + 0.05), OVERRIDES.get(c.id, {}).get("satcap", 99.0))
        hl = [i for i in f["idx"] if i in OVERRIDES.get(c.id, {}).get("highlight", [])]   # a highlight that is a lighter
        if hl:                                                   # hue (Cyclops' cyan) but not lighter in HLS: a step above the main shade
            ref = max((i for i in f["idx"] if i not in hl), key=lambda i: c_use(c)[i])
            ref = OVERRIDES[c.id].get("hlref", ref)   # (the shade the highlight steps up from, when not the most used one)
            h, l, s = hls(new0[ref])
            for i in hl: new0[i] = from_rgb(pal0[i], *colorsys.hls_to_rgb(h / 360, min(0.95, l + 0.13), s))
        ls = [i for i in f["idx"] if i in OVERRIDES.get(c.id, {}).get("lumasteps", [])]   # shades that differ from the main one
        if ls:                                     # by hue more than by HLS lightness (Wolverine's yellow): keep how much darker they look
            def luma(v): r, g, b = to_rgb(v); return 0.299 * r + 0.587 * g + 0.114 * b
            ref = max((i for i in f["idx"] if i not in ls), key=lambda i: c_use(c)[i])
            h, l, s = hls(new0[ref])
            ls.sort(key=lambda i: -luma(pal0[i]))
            gap = 0.08   # (a bit more than one 4-bit step, so neighbours never land on the same value)
            if l < 0.06 + gap * len(ls):   # a very dark main colour: lift it so the darker shades still fit under it
                l = 0.06 + gap * len(ls); new0[ref] = from_rgb(pal0[ref], *colorsys.hls_to_rgb(h / 360, l, s))
            prev = l
            for i in ls:
                hi, _, si = hls(new0[i])
                nl = min(l * luma(pal0[i]) / max(1e-3, luma(pal0[ref])), prev - gap)
                nl = max(nl, OVERRIDES[c.id].get("minL", {}).get(i, 0.05))
                cs = OVERRIDES[c.id].get("coolshadow", {}).get(i)
                if cs and s >= 0.5:   # a strong colour's shadow leans to purple, up to cs degrees (as the game's navy under cyan)
                    d = ((280 - hi + 180) % 360) - 180; hi = (hi + max(-cs, min(cs, d))) % 360; si = max(si, 0.5)
                new0[i] = from_rgb(pal0[i], *colorsys.hls_to_rgb(hi / 360, max(0.05, nl), si)); prev = nl
        if HL_RULE(c.id) and not (set(f["idx"]) & set(OVERRIDES.get(c.id, {}).get("skintone", []))):
            spread_up(c, f, new0, pal0)
        ph = set(f["idx"]) & set(OVERRIDES.get(c.id, {}).get("palehair", []))   # hair = this family's dark shades:
        if ph and ((t[2] < 0.25 and t[1] > 0.45) or t[1] >= 0.8):                # a white / light grey family: a dark, muted
            for i in ph:                                                         # brown (also the trim's outline: not orange)
                h, l, s = hls(pal0[i])
                new0[i] = from_rgb(pal0[i], *colorsys.hls_to_rgb(30 / 360, l * 0.75, 0.4))
    for i, j in OVERRIDES.get(c.id, {}).get("outline", {}).items():   # a fixed outline colour (same in every built-in set) that
        if new0[j] == pal0[j]: continue                                 # follows colour j: as much darker than j as in the game
        def luma(v): r, g, b = to_rgb(v); return 0.299 * r + 0.587 * g + 0.114 * b
        h, l, s = hls(new0[j])
        nl = max(0.05, min(l * luma(pal0[i]) / max(1e-3, luma(pal0[j])), l - 0.08))
        new0[i] = from_rgb(pal0[i], *colorsys.hls_to_rgb(h / 360, nl, min(s, 0.7)))
    for i, j in OVERRIDES.get(c.id, {}).get("edgeskin", {}).items():   # a dark skin shade that also edges costume colour j:
        h, l, s = hls(new0[j])                                          # unless j stays a real gold / yellow, a dark muted
        if new0[j] != pal0[j] and not (s >= 0.5 and l >= 0.4 and hue_dist(h, 45) <= 20):   # plum (cool colours) or brown
            warm = s < 0.15 or hue_dist(h, 30) <= 40                                         # (greys / browns) (user 2026-12-21)
            new0[i] = from_rgb(pal0[i], *colorsys.hls_to_rgb((25 if warm else 320) / 360, 0.24 if l >= 0.3 else 0.2, 0.3))
    # "warmline": {i: [skin colour j, weight]}: colour i (a line across the face) blended toward the skin's dark shade j (SonSon 13)
    for i, (j, w) in OVERRIDES.get(c.id, {}).get("warmline", {}).items():
        a = [((new0[i] >> s) & 15) / 15 for s in (8, 4, 0)]; h, l, s = hls(pal0[j]); b = colorsys.hls_to_rgb(h / 360, min(l, hls(new0[i])[1]), s)
        new0[i] = from_rgb(pal0[i], *[x * (1 - w) + y * w for x, y in zip(a, b)])
    # "vivid": {i: ref}: colour i a vivid (twice as saturated; muted themes stay muted: Gunmetal), lighter version of colour ref's hue (Cable's boot highlights)
    for i, r in OVERRIDES.get(c.id, {}).get("vivid", {}).items():
        h, l, s = hls(new0[r])
        new0[i] = from_rgb(pal0[i], *(colorsys.hls_to_rgb(h / 360, min(0.72, max(0.55, l + 0.18)), min(1.0, s * 2)) if s >= 0.12 else colorsys.hls_to_rgb(0, 0.85, 0)))
    for i, k in OVERRIDES.get(c.id, {}).get("accent", {}).items():   # a small accent (Rogue's belt): a strong mid shade of
        if k < len(targets) and targets[k]:                              # theme colour k (a grey theme colour: the other one)
            h, l, s = hex_hls(targets[k])
            if s < 0.25 or l > 0.85 or l < 0.12:
                h2, l2, s2 = hex_hls(targets[1 - k]) if len(targets) > 1 and targets[1 - k] else (h, l, s)
                if s2 >= 0.25 and 0.12 <= l2 <= 0.85: h, s = h2, s2
                else: h, s = 0, 1.0   # both grey: the game's red
            new0[i] = from_rgb(pal0[i], *colorsys.hls_to_rgb(h / 360, 0.45, max(0.75, s)))
    for i, k in OVERRIDES.get(c.id, {}).get("shine", {}).items():   # a white shine spot (Rogue's chest): unless theme colour k
        if k < len(targets) and targets[k]:                             # is near white, a light shade of it (user 2026-12-21)
            h, l, s = hex_hls(targets[k])
            if not (l >= 0.9 or (l >= 0.75 and s < 0.35)):
                new0[i] = from_rgb(pal0[i], *colorsys.hls_to_rgb(h / 360, 0.86, min(0.9, max(0.5, s) if s >= 0.25 else s)))   # (grey: light grey)
            elif pal0[i] & 0xFFF != 0xFFF:   # a tinted shine (Cap's light cyan) and a near-white theme colour: that colour
                new0[i] = from_rgb(pal0[i], *colorsys.hls_to_rgb(h / 360, max(0.86, l), s))
    for i, cap in OVERRIDES.get(c.id, {}).get("idxmaxL", {}).items():   # a colour that must stay dark (it is also an outline)
        h, l, s = hls(new0[i])
        if l > cap: new0[i] = from_rgb(new0[i], *colorsys.hls_to_rgb(h / 360, cap, s))
    ss = OVERRIDES.get(c.id, {}).get("skinset")   # a chosen skin tone for this palette (the skin as one family)
    if ss and name in ss["tones"]:
        ix = ss["idx"]; ls = [hls(pal0[i])[1] for i in ix]
        sf = {"grey": False, "h": circ_mean([hls(pal0[i])[0] for i in ix], [1] * len(ix)), "S": sum(hls(pal0[i])[2] for i in ix) / len(ix),
              "L": sum(ls) / len(ls), "lmin": min(ls), "lmax": max(ls)}
        for i in ix: new0[i] = map_colour(pal0[i], sf, hex_hls(ss["tones"][name]))
    remap = {pal0[i]: new0[i] for i in range(1, 16) if pal0[i] != new0[i]}
    out = [new0]
    masks = FX.get(c.id, [0] + [0xFFFE] * 7)
    for p in range(1, 8):
        row = list(pals[p])
        for i in range(1, 16):
            if (masks[p] >> i) & 1: continue
            if row[i] in remap: row[i] = remap[row[i]]
        out.append(row)
    # "subpal": colour groups of another palette (Tron Bonne herself is palette 1, her mech palette 0) themed too:
    # {palette: [[indices, theme colour k, soft]]}; soft = a light, muted version (her jacket) (user 2026-12-21)
    for p, groups in OVERRIDES.get(c.id, {}).get("subpal", {}).items():
        src = pals[p]
        for ix, k, soft in groups:
            tk = targets[k] if k < len(targets) and targets[k] else targets[0]
            th, tl, ts = hex_hls(tk)
            if soft in ("glow", "tint", "vivid") and ts < 0.25 and (soft != "glow" or OVERRIDES[c.id].get("glowhue")):   # (grey / pale: another theme colour's hue; Abyss horns)
                for alt in [x for x in targets if x]:
                    ah, al, as_ = hex_hls(alt)
                    if as_ >= 0.25: th, ts = ah, as_; break
            if soft == "glow": tl, ts = max(tl, 0.6), (max(ts, 0.7) if ts >= 0.25 else ts)   # (a bright blade: Hayato's sword)
            elif soft == "vivid": tl, ts = min(0.55, max(tl, 0.4)), max(ts, 0.75)   # (a saturated mid colour, never white / grey: Gambit's hair + chest)
            elif soft == "tint": tl, ts = min(0.78, max(tl, 0.66)), min(0.85, max(ts, 0.55))   # (a light, clearly coloured version: Sakura's blouse, never white)
            elif soft == "skin": th, tl, ts = skin_tone((th, tl, ts)); tl = min(tl, 0.36)   # (Chun-Li's tights = her skin's dark shades: a skin tone)
            elif soft == "dark": tl, ts = min(tl, 0.22), min(ts, 0.45)   # (dark + muted: Chun-Li's tights are also her hair / skin edges, as A1 / A2)
            elif soft: tl, ts = max(tl, 0.72), min(ts, 0.35)
            ls = [hls(src[i])[1] for i in ix]
            sf = {"grey": False, "h": circ_mean([hls(src[i])[0] for i in ix], [1] * len(ix)),
                  "S": sum(hls(src[i])[2] for i in ix) / len(ix), "L": sum(ls) / len(ls), "lmin": min(ls), "lmax": max(ls)}
            for i in ix: out[p][i] = map_colour(src[i], sf, (th, tl, ts))
            if soft == "tint":   # every shade the theme's hue and saturation (white / grey shades would stay white)
                for i in ix: out[p][i] = from_rgb(out[p][i], *colorsys.hls_to_rgb(th / 360, min(0.86, hls(out[p][i])[1]), ts))
    # "blendto": {i: [j, w]}: palette-0 colour i blended toward colour j (after the above) by w (Chun-Li's thigh shine -> her tights)
    for i, (j, w) in OVERRIDES.get(c.id, {}).get("blendto", {}).items():
        a = [((out[0][i] >> s) & 15) / 15 for s in (8, 4, 0)]; b = [((out[0][j] >> s) & 15) / 15 for s in (8, 4, 0)]
        out[0][i] = from_rgb(pals[0][i], *[x * (1 - w) + y * w for x, y in zip(a, b)])
    for i, (j, dl) in OVERRIDES.get(c.id, {}).get("darkerof", {}).items():   # colour i = colour j a little darker (Sakura's blouse outline), after subpal
        h, l, s = hls(out[0][j]); old = out[0][i]; v = from_rgb(old, *colorsys.hls_to_rgb(h / 360, max(0.0, min(0.93, l - dl)), s))   # (a negative dl: lighter, Captain Commando's pants highlight)
        for p in range(8):
            if out[p][i] == old: out[p][i] = v
    for j, lo in OVERRIDES.get(c.id, {}).get("shademin", {}).items():   # the main shade of a shadeof ramp kept light enough for its shades to show
        h, l, s = hls(out[0][j])
        if l < lo:
            old = out[0][j]; v = from_rgb(old, *colorsys.hls_to_rgb(h / 360, lo, s))
            for p in range(8):
                if out[p][j] == old: out[p][j] = v
    for i, (j, fr) in OVERRIDES.get(c.id, {}).get("shadeof", {}).items():   # colour i = colour j at a fraction of its lightness (a ramp the game shades by hue only: Colossus's shirt)
        h, l, s = hls(out[0][j]); old = out[0][i]; v = from_rgb(old, *colorsys.hls_to_rgb(h / 360, max(0.0, min(1.0, l * fr)), s))
        for p in range(8):
            if out[p][i] == old: out[p][i] = v
    for i, lo in OVERRIDES.get(c.id, {}).get("idxminL", {}).items():   # a colour that must stay light (Charlie's hair, Sakura's blouse), after subpal
        h, l, s = hls(out[0][i])
        if l < lo:
            old = out[0][i]; v = from_rgb(old, *colorsys.hls_to_rgb(h / 360, lo, s))
            for p in range(8):
                if out[p][i] == old: out[p][i] = v
    # "skinfrom": {"set": s, "idx": [...], "tones": {name: [dh, dl, ds]}}: these colours copied from built-in set s, shifted (Chun-Li's darker A2 skin)
    sfl = OVERRIDES.get(c.id, {}).get("skinfrom")   # (a list: several groups, e.g. skin and hair apart)
    for sf2 in (sfl if isinstance(sfl, list) else [sfl] if sfl else []):
        if name not in sf2["tones"]: continue
        tn = sf2["tones"][name]; dh, dl, ds = tn[:3]; src = c.set_palettes(tn[3] if len(tn) > 3 else sf2["set"])[0]   # (a 4th value: another set)
        for i in sf2["idx"]:
            h, l, s = hls(src[i]); v = from_rgb(pals[0][i], *colorsys.hls_to_rgb(((h + dh) % 360) / 360, max(0.0, min(1.0, l * (1 + dl) if sf2.get("scale") else l + dl)), max(0.0, min(1.0, s + ds))))   # ("scale": dl a fraction of the lightness, so the dark shades stay apart)
            old = out[0][i]
            for p in range(8):
                if out[p][i] == old: out[p][i] = v
    # "samerow": {palette: [indices]}: those colours of another palette copied from palette 0, last, as the built-ins have
    # them (Shuma-Gorath's palette 1 = palette 0's colours 1-8 in every built-in set: user 2026-12-21)
    for p, ix in OVERRIDES.get(c.id, {}).get("samerow", {}).items():
        for i in ix: out[p][i] = out[0][i]
    return out

def too_close(a, b, idx, use, limit):
    """Two palettes look alike: usage-weighted colour distance over the recoloured colours of palette 0."""
    import math
    d = 0; n = 0
    for i in idx:
        ra, ga, ba = to_rgb(a[i]); rb, gb, bb = to_rgb(b[i]); w = use[i] + 1
        d += math.sqrt((ra - rb) ** 2 + (ga - gb) ** 2 + (ba - bb) ** 2) * w; n += w
    return n and d / n < limit

def themes_for(c, analysis):
    """[(name, 8 palettes)] for character c: its signature themes, then library themes in a per-character order,
    skipping ones that look like a built-in colour set or an earlier pick (looser when that leaves too few)."""
    builtins = [c.set_palettes(s)[0] for s in range(6)]
    skin = set(OVERRIDES.get(c.id, {}).get("skintone", []))   # (a skin tone isn't what tells two costumes apart)
    idx = [i for f in analysis[2] for i in f["idx"] if i not in skin]; use = usage(c)
    cands = [(n, list(t)) for n, *t in SIGNATURE.get(c.id, [])]
    lib = sorted(THEMES, key=lambda t: hashlib.md5(("%02X" % c.id + t[0]).encode()).hexdigest())
    if OVERRIDES.get(c.id, {}).get("vividset"):   # strong, saturated themes first, pale / muted ones only to fill up (Bone Wolverine, user 2026-12-21)
        def _strong(t):
            r, g, b = (int(t[1][i:i + 2], 16) / 255 for i in (1, 3, 5)); _, l, s = colorsys.rgb_to_hls(r, g, b)
            return s >= 0.45 and 0.22 <= l <= 0.72
        lib = [t for t in lib if _strong(t)] + [t for t in lib if not _strong(t)]
    cands += [(n, list(t)) for n, *t in lib]
    made = [(n, apply(c, analysis, t, n)) for n, t in cands]
    for limit in (0.16, 0.12, 0.08, 0.05, 0.0):
        picked = []
        for name, pals in made:
            if len(picked) >= PER_CHAR: break
            if any(too_close(pals[0], b, idx, use, limit) for b in builtins) or \
               any(too_close(pals[0], p[1][0], idx, use, limit) for p in picked): continue
            picked.append((name, pals))
        if len(picked) >= PER_CHAR: break
    return picked
# ---------------------------------------------------------------- output
def file_name(n): return re.sub(r"[^A-Za-z0-9 _-]", "", n).strip()[:40]

def palette_json(c, k, name, pals):
    return {"kind": "palette", "name": name, "file": file_name(name), "char": c.id, "charName": mvc2spr.NAMES[c.id],
            "base": 0, "created": CREATED_BASE + k, "named": True, **({"steady": True} if c.id in STEADY else {}), "colors": pals}

def write_all(out_dir):
    n = 0
    for ch in CHARS:
        c = mvc2spr.Char(ch); a = analyse(c)
        d = os.path.join(out_dir, "%02X" % ch); os.makedirs(d, exist_ok=True)
        for k, (name, pals) in enumerate(themes_for(c, a)):
            with open(os.path.join(d, file_name(name) + ".json"), "w", encoding="utf-8", newline="\n") as f:
                json.dump(palette_json(c, k, name, pals), f, separators=(",", ":"))
            n += 1
        print("%02X %-18s %d" % (ch, mvc2spr.NAMES[ch], len(os.listdir(d))))
    print(n, "palettes ->", out_dir)

# ---------------------------------------------------------------- previews
def idle_frame(c):
    for g, a, steps in c.anims():
        if g == 0: return steps[0][0]
    return 0

def sprite(c, frame, pals, W=200, H=200):
    from PIL import Image
    buf = c.draw_frame(frame, W, H, W // 2, H - 14)
    return Image.frombytes("RGBA", (W, H), mvc2spr.render_rgba(c, buf, W, H, pals))

def crop_box(c, frame, W=200, H=200):
    buf = c.draw_frame(frame, W, H, W // 2, H - 14)
    xs = [i % W for i, v in enumerate(buf) if v]; ys = [i // W for i, v in enumerate(buf) if v]
    return (max(0, min(xs) - 6), max(0, min(ys) - 6), min(W, max(xs) + 7), min(H, max(ys) + 7)) if xs else (0, 0, W, H)

def sheet(ch, path):
    from PIL import Image, ImageDraw, ImageFont
    c = mvc2spr.Char(ch); a = analyse(c); frame = idle_frame(c)
    # the game's 6 built-in colour sets first (user 2026-12-21: show them with the named ones)
    items = [(b + " (game)", c.set_palettes(s)) for s, b in enumerate(["LP", "LK", "HP", "HK", "A1", "A2"])] + themes_for(c, a)
    box = crop_box(c, frame)
    sw, sh = box[2] - box[0], box[3] - box[1]
    scale = 2 if max(sw, sh) <= 150 else 1
    cw, chh = max(sw * scale, 150) + 10, sh * scale + 30
    cols = 8; rows = (len(items) + cols - 1) // cols
    try: font = ImageFont.truetype("segoeui.ttf", 13); big = ImageFont.truetype("segoeuib.ttf", 20)
    except Exception: font = big = ImageFont.load_default()
    img = Image.new("RGB", (cols * cw + 10, rows * chh + 46), (34, 36, 44))
    d = ImageDraw.Draw(img)
    d.text((10, 10), "%s - %d named palettes (yellow labels: the game's own 6 colour sets)" % (mvc2spr.NAMES[ch], len(items) - 6), font=big, fill=(240, 240, 240))
    for k, (name, pals) in enumerate(items):
        x = 10 + (k % cols) * cw; y = 46 + (k // cols) * chh
        # checker of two stage-ish backgrounds so readability on light and dark shows
        d.rectangle([x, y, x + cw - 6, y + chh - 24], fill=(92, 104, 122) if (k // cols + k) % 2 else (150, 132, 108))
        sp = sprite(c, frame, pals).crop(box)
        if scale > 1: sp = sp.resize((sw * scale, sh * scale), Image.NEAREST)
        img.paste(sp, (x + (cw - 6 - sp.width) // 2, y + 2), sp)
        d.text((x + 2, y + chh - 22), name, font=font, fill=(255, 220, 130) if k < 6 else (235, 235, 235))
    img.save(path)
    print(path)

def families_sheet(path):
    from PIL import Image, ImageDraw, ImageFont
    font = ImageFont.load_default()
    rowh = 26; img = Image.new("RGB", (900, rowh * len(CHARS) + 10), (30, 30, 36)); d = ImageDraw.Draw(img)
    for n, ch in enumerate(CHARS):
        c = mvc2spr.Char(ch); pal, info, fams = analyse(c); y = 5 + n * rowh
        d.text((5, y + 6), "%02X %s" % (ch, mvc2spr.NAMES[ch]), font=font, fill=(230, 230, 230))
        famof = {}
        for k, f in enumerate(fams):
            for i in f["idx"]: famof[i] = "F%d %d%%" % (k + 1, round(f["share"] * 100))
        for r, kind in info:
            for i in r:
                x = 150 + i * 46
                d.rectangle([x, y, x + 40, y + 12], fill=tuple(int(v * 255) for v in to_rgb(pal[i])))
                lab = famof.get(i, kind)
                d.text((x, y + 13), lab, font=font, fill=(200, 200, 200))
            x0 = 150 + r[0] * 46 - 3
            d.line([x0, y, x0, y + 24], fill=(255, 255, 0))
    img.save(path); print(path)

def overview(chars, path, per=9):
    """Quick check: one row per character, the game's LP colours then the first `per` named palettes."""
    from PIL import Image, ImageDraw, ImageFont
    font = ImageFont.load_default()
    cw, chh = 110, 130
    img = Image.new("RGB", (120 + cw * (per + 1), chh * len(chars)), (34, 36, 44)); d = ImageDraw.Draw(img)
    for n, ch in enumerate(chars):
        c = mvc2spr.Char(ch); a = analyse(c); fr = idle_frame(c); box = crop_box(c, fr)
        items = [("LP", c.set_palettes(0))] + themes_for(c, a)[:per]
        d.text((4, n * chh + 50), "%02X %s" % (ch, mvc2spr.NAMES[ch]), font=font, fill=(230, 230, 230))
        for k, (name, pals) in enumerate(items):
            sp = sprite(c, fr, pals).crop(box); sp.thumbnail((cw - 6, chh - 16))
            x = 120 + k * cw; y = n * chh
            d.rectangle([x, y + 2, x + cw - 4, y + chh - 14], fill=(92, 104, 122) if k % 2 else (150, 132, 108))
            img.paste(sp, (x + (cw - 4 - sp.width) // 2, y + chh - 14 - sp.height), sp)
            d.text((x + 2, y + chh - 12), name[:18], font=font, fill=(230, 230, 230))
    img.save(path); print(path)

if __name__ == "__main__":
    os.makedirs(DUMP, exist_ok=True)
    cmd = sys.argv[1] if len(sys.argv) > 1 else "sheet"
    if cmd == "sheet":
        for a in sys.argv[2:] or ["00"]: sheet(int(a, 16), os.path.join(DUMP, "sheet_%s.png" % a.upper()))
    elif cmd == "families": families_sheet(os.path.join(DUMP, "families.png"))
    elif cmd == "overview":
        for p in range(0, len(CHARS), 14): overview(CHARS[p:p + 14], os.path.join(DUMP, "overview_%d.png" % (p // 14 + 1)))
    elif cmd == "write": write_all(sys.argv[2] if len(sys.argv) > 2 else os.path.join(DUMP, "files"))
