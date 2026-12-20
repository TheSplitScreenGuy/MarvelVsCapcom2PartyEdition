# Builds an 8-tile game-select carousel (3 front, 5 back) for the collection's
# ui\1_menu\13_gameSelect\game_select_2 GUI file: clones MvC2's tile group (tile 5) as a new tile 6
# ("Party Edition", texture gSel_Jacket20_BM) and regenerates every tile's R01..R08 / L01..L08 /
# G01..G08 sequences for an 8-slot ring.  Usage: carousel8.py <in.gui> <out.gui> [--roundtrip]
#
# Ring slots (slot = (selected - tile) mod N): 0 centre, 1 front-left, 2..N-2 back row left->right,
# N-1 front-right.  Sequence semantics (game code): R0k = rotate so that ring index k (mod N) is
# selected, L0k = rotate the other way so that ring index (N-k) mod N is selected, G0k = static, ring
# index k-1 selected (used for the hidden-language carousel).
import struct, sys
sys.path.insert(0, __import__('os').path.dirname(__file__))
from gui import Gui

ALIGN = 16
NEW_TEX_ID = 52
NEW_TEX_PATH = 'ui\\1_menu\\13_gameSelect\\tex\\gSel_Jacket20_BM'
SRC_TEX_ID = 45            # gSel_Jacket05_BM (MvC2)
N8 = 8
# slot geometry for the 8-ring: (PosX, PosY, Scale, Priority)
GEO8 = [(0, 0, 1.0, 7), (-380, 0, 1.0, 5), (-640, -204, 0.8, 3), (-320, -204, 0.8, 1), (0, -204, 0.8, 0),
        (320, -204, 0.8, 1), (640, -204, 0.8, 3), (380, 0, 1.0, 5)]
M8TO7 = [0, 1, 2, 3, 3, 4, 5, 6]   # appearance (tint) template slot in the original 7-ring
ROLES = 7                           # objects per tile group (Null + 6 layers)

def pad(b):
    return b + b'\0' * ((-len(b)) % ALIGN)

class Editor:
    def __init__(self, data):
        self.g = Gui(data)
        g = self.g
        self.d = data
        # raw chunks by distinct offset
        offs = sorted(set(v for k, v in g.o.items() if k not in ('cameraSetting', 'instExeParam') and v))
        self.order = offs
        self.chunk = {}
        for i, o in enumerate(offs):
            end = offs[i + 1] if i + 1 < len(offs) else len(data)
            self.chunk[o] = data[o:end]
        self.T = {k: [bytearray(e) for e in v] for k, v in g.t.items()}
        self.kv8 = bytearray(self.chunk[g.o['kv8']])
        self.kv32 = bytearray(self.chunk[g.o['kv32']])
        self.kv128 = bytearray(self.chunk[g.o['kv128']])
        self.strings = bytearray(self.chunk[g.o['string']])

    # ---- pools ----
    def add_kv32(self, fmt, *vals):
        off = len(self.kv32)
        self.kv32 += struct.pack('<' + fmt, *vals)
        return off
    def add_string(self, s):
        off = len(self.strings)
        self.strings += s.encode('ascii') + b'\0'
        return off

    # ---- object helpers on self.T ----
    def o_get(self, i, fmt, off):
        return struct.unpack_from(fmt, self.T['object'][i], off)[0]
    def o_set(self, i, fmt, off, v):
        struct.pack_into(fmt, self.T['object'][i], off, v)
    def obj_name(self, i):
        a = self.o_get(i, '<I', 16)
        return self.strings[a:self.strings.index(b'\0', a)].decode('ascii')

    def insert_objects(self, at, entries):
        n = len(entries)
        for e in self.T['object']:
            for off in (8, 12):
                v = struct.unpack_from('<i', e, off)[0]
                if v >= at: struct.pack_into('<i', e, off, v + n)
        for a in self.T['animation']:
            root = struct.unpack_from('<I', a, 12)[0]
            if root >= at: struct.pack_into('<I', a, 12, root + n)
        self.T['object'][at:at] = entries

    # ---- build ----
    def build(self):
        g = self.g
        h = dict(g.h)
        o = dict(g.o)
        counts = {'animation': 'animationNum', 'sequence': 'sequenceNum', 'object': 'objectNum',
                  'objSequence': 'objSequenceNum', 'initParam': 'initParamNum', 'param': 'paramNum',
                  'instance': 'instanceNum', 'flow': 'flowNum', 'flowProcess': 'flowProcessNum',
                  'texture': 'textureNum', 'key': 'keyNum'}
        for t, c in counts.items():
            h[c] = len(self.T[t])
        replaced = {g.o[t]: b''.join(self.T[t]) for t in counts if g.o[t]}
        replaced[g.o['kv8']] = bytes(self.kv8)
        replaced[g.o['kv32']] = bytes(self.kv32)
        replaced[g.o['kv128']] = bytes(self.kv128)
        replaced[g.o['string']] = bytes(self.strings)
        out = bytearray(self.d[:self.order[0]])
        newpos = {}
        for off in self.order:
            newpos[off] = len(out)
            if off in replaced:
                body = replaced[off]
                # keep the original chunk's trailing padding length behaviour: pad to 16
                out += pad(body) if body != self.chunk[off] else self.chunk[off]
            else:
                out += self.chunk[off]
        for k, v in o.items():
            if k in ('cameraSetting', 'instExeParam') or not v: continue
            o[k] = newpos[v]
        struct.pack_into('<I', out, 8, len(out))
        from gui import H_COUNTS, H_OFFS
        struct.pack_into('<34I', out, 24, *[h[k] for k in H_COUNTS])
        struct.pack_into('<32Q', out, 168, *[o[k] for k in H_OFFS])
        return bytes(out)

    # ---- the carousel edit ----
    def carousel(self, anim_index, fmt='Null%02d', ROLES=ROLES):
        g = self.g
        A = self.T['animation'][anim_index]
        root = struct.unpack_from('<I', A, 12)[0]
        nobj = struct.unpack_from('<H', A, 4)[0]
        seq_idx = struct.unpack_from('<I', A, 24)[0]
        nseq = struct.unpack_from('<H', A, 6)[0]
        assert nseq == 31
        names = {self.obj_name(i): i for i in range(root, root + nobj)}
        groups = [names[fmt % n] for n in range(7)]
        for n in range(7):
            assert groups[n] + ROLES == (groups[n + 1] if n < 6 else groups[6] + ROLES)
        # snapshot original objseq blocks of tile 0 (templates) before anything changes
        def osi(i): return self.o_get(i, '<I', 40)
        tmpl = [[bytes(self.T['objSequence'][osi(groups[0] + r) + s]) for s in range(31)] for r in range(ROLES)]
        # --- clone tile 5 group as new tile, inserted before Null06
        src = groups[2]          # MvC2 (groups are in reverse game order: Null0N = game (7-N) % 7)
        at = groups[3]
        max_id = max(self.o_get(i, '<I', 0) for i in range(root, root + nobj))
        new = []
        for r in range(ROLES):
            e = bytearray(self.T['object'][src + r])
            struct.pack_into('<I', e, 0, max_id + 1 + r)
            nm = self.obj_name(src + r).replace('02', '07') if ROLES > 2 else self.obj_name(src + r).replace('020', '070')
            struct.pack_into('<I', e, 16, self.add_string(nm))
            for off in (8, 12):   # internal links: relative to the group
                v = struct.unpack_from('<i', e, off)[0]
                if src <= v < src + ROLES: struct.pack_into('<i', e, off, at + (v - src))   # final index
            # own objseq block (copy of tile 5's)
            base = len(self.T['objSequence'])
            for s in range(31):
                self.T['objSequence'].append(bytearray(self.T['objSequence'][osi(src + r) + s]))
            struct.pack_into('<I', e, 40, base)
            # own init params (texture swap for the jacket layers)
            ipi = struct.unpack_from('<I', e, 32)[0]; ipn = e[4]
            nb = len(self.T['initParam'])
            for k in range(ipn):
                ip = bytearray(self.T['initParam'][ipi + k])
                if ip[8] == 7:   # TEXTURE
                    vo = struct.unpack_from('<I', ip, 24)[0]
                    if struct.unpack_from('<I', self.kv32, vo)[0] in self.jacket_ids:
                        self.src_tex = struct.unpack_from('<I', self.kv32, vo)[0]
                        struct.pack_into('<I', ip, 24, self.add_kv32('I', NEW_TEX_ID))
                self.T['initParam'].append(ip)
            struct.pack_into('<I', e, 32, nb)
            new.append(e)
        # Null05.next -> new Null; new Null.next -> Null06 (index 'at' before shift = Null06)
        struct.pack_into('<i', new[0], 8, at + ROLES)  # Null06 after the insert
        self.insert_objects(at, new)
        self.o_set(src, '<i', 8, at)                    # Null05.next = new Null (not shifted: set after)
        struct.pack_into('<H', A, 4, nobj + ROLES)
        draw = struct.unpack_from('<H', A, 8)[0]
        struct.pack_into('<H', A, 8, draw + ROLES - 1)
        idx = lambda n: groups[n] + (ROLES if groups[n] >= at else 0)
        tiles = [idx(0), idx(6), idx(5), idx(4), idx(3), idx(2), at, idx(1)]   # ring: games 0..5, Party, Punisher
        # --- regenerate sequences
        for t, base in enumerate(tiles):
            for r in range(ROLES):
                obj = base + r
                oid = self.o_get(obj, '<I', 0)
                ob = osi(obj)
                for k in range(1, N8 + 1):
                    for kind, sidx in (('R', k), ('L', 10 + k), ('G', 20 + k)):
                        if kind == 'R':
                            s = k % N8; after = (s - t) % N8; before = (after - 1) % N8
                        elif kind == 'L':
                            s = (N8 - k) % N8; after = (s - t) % N8; before = (after + 1) % N8
                        else:
                            s = k - 1; after = (s - t) % N8; before = after
                        a7, b7 = M8TO7[after], M8TO7[before]
                        if kind == 'R':
                            if a7 == b7: a7 = 4
                            ts = a7 if a7 else 7
                        elif kind == 'L':
                            if a7 == b7: a7 = 3
                            ts = 10 + ((7 - a7) % 7 or 7)
                        else:
                            ts = 20 + a7 + 1
                        e = bytearray(tmpl[r][ts])
                        self.retarget(e, oid, r == 0, kind, before, after)
                        self.T['objSequence'][ob + sidx] = e
            # recompute object apn
        for i in range(root, root + nobj + ROLES):
            ob = osi(i)
            apn = sum(self.T['objSequence'][ob + s][3] for s in range(31))
            self.T['object'][i][5] = min(apn, 255)
        tot = sum(self.T['object'][i][5] for i in range(root, root + nobj + ROLES))
        struct.pack_into('<H', A, 10, tot)

    def retarget(self, e, oid, is_null, kind, before, after):
        """Give an objseq (copied from a template) its own params with this object's ParentID; for the
        Null (position) layer write the 8-ring geometry."""
        pn, pi = e[3], struct.unpack_from('<I', e, 16)[0]
        ipn, ipi = e[2], struct.unpack_from('<I', e, 8)[0]
        if pn:
            nb = len(self.T['param'])
            for k in range(pn):
                p = bytearray(self.T['param'][pi + k])
                struct.pack_into('<I', p, 12, oid)
                if is_null:
                    name = self.g.s(struct.unpack_from('<I', p, 16)[0])
                    v0, v1 = self.geo(name, before), self.geo(name, after)
                    fmt = 'i' if name == 'Priority' else 'f'
                    struct.pack_into('<I', p, 32, self.add_kv32(fmt * 2, v0, v1))
                self.T['param'].append(p)
            struct.pack_into('<I', e, 16, nb)
        if ipn and is_null:
            nb = len(self.T['initParam'])
            for k in range(ipn):
                ip = bytearray(self.T['initParam'][ipi + k])
                name = self.g.s(struct.unpack_from('<I', ip, 16)[0])
                fmt = 'i' if name == 'Priority' else 'f'
                struct.pack_into('<I', ip, 24, self.add_kv32(fmt, self.geo(name, after)))
                self.T['initParam'].append(ip)
            struct.pack_into('<I', e, 8, nb)

    @staticmethod
    def geo(name, slot):
        x, y, s, p = GEO8[slot]
        return {'PosX': float(x), 'PosY': float(y), 'SclX': s, 'SclY': s, 'Priority': p}[name]

if __name__ == '__main__':
    data = open(sys.argv[1], 'rb').read()
    ed = Editor(data)
    if '--roundtrip' in sys.argv:
        out = ed.build()
        print('roundtrip identical:', out == data, len(out), len(data))
        sys.exit(0)
    ed.jacket_ids = {struct.unpack_from('<I', t)[0] for t in ed.T['texture'] if b'gSel_Jacket' in ed.strings[struct.unpack_from('<I', t, 48)[0]:][:64]}
    ed.src_tex = None
    for a in (2, 3):
        ed.carousel(a)
        ed.carousel(a, 'Null%02d0', 2)
    tex = bytearray(next(t for t in ed.T['texture'] if struct.unpack_from('<I', t)[0] == ed.src_tex))
    p = struct.unpack_from('<I', tex, 48)[0]; print('source jacket', ed.strings[p:ed.strings.index(b'\0', p)].decode())
    struct.pack_into('<I', tex, 0, NEW_TEX_ID)
    struct.pack_into('<I', tex, 48, ed.add_string(NEW_TEX_PATH))
    struct.pack_into('<I', tex, 56, ed.add_string(NEW_TEX_PATH.split('\\')[-1]))
    ed.T['texture'].append(tex)
    open(sys.argv[2], 'wb').write(ed.build())
    print('written', sys.argv[2])
