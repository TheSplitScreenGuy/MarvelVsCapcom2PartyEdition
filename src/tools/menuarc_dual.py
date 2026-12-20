"""menu.arc with both game-select layouts (user, 2026-11-21: Party Edition offline only):
  ui\\1_menu\\13_gameSelect\\game_select_2  = the ORIGINAL 7-tile layout (used by Online Play's High Score
                                            Challenge, which reuses the Select Game screen)
  ui\\1_menu\\13_gameSelect\\game_select_8  = the 8-tile carousel (Party Edition tile), loaded offline: the
                                            DLL points the Select Game init at this name (selgame.cpp)
Takes the original archive (build\\menu.arc.orig) and the 8-tile build (build\\menu.arc from carousel8.py),
writes the combined archive.
usage: python -I menuarc_dual.py <arcpack.py> <orig.arc> <eight.arc> <out.arc>"""
import importlib.util, sys

spec = importlib.util.spec_from_file_location('arcpack', sys.argv[1])
ap = importlib.util.module_from_spec(spec); spec.loader.exec_module(ap)
NAME = 'ui\\1_menu\\13_gameSelect\\game_select_2'
NAME8 = 'ui\\1_menu\\13_gameSelect\\game_select_8'

_, orig_ents, _ = ap.read(sys.argv[2])
ver, ents, first = ap.read(sys.argv[3])
orig = {e['name']: e for e in orig_ents}
by = {e['name']: e for e in ents}
if NAME8 in by:
    sys.exit('already dual (has %s)' % NAME8)
eight = dict(by[NAME])
eight['name'] = NAME8
# The 7-tile layout back under its own name (same type / flags / size as the original archive's).
o = orig[NAME]
by[NAME].update(comp=o['comp'], size=o['size'], flags=o['flags'], type=o['type'])
ents.insert(ents.index(by[NAME]) + 1, eight)
ap.write(sys.argv[4], ver, ents, first)
print('entries', len(ents), '| original layout restored, 8-tile layout as', NAME8)
