# MT Framework rGUI (MHGU layout, version 141077) reader/writer for the collection's menu files.
# Layout per Fexty12573/mhw-gui-editor (MHGU paths). Usage as a module: g = Gui(bytes); g.build() -> bytes
import struct, sys

H_COUNTS = ['instanceID','flowID','variableID','startInstanceIndex','animationNum','sequenceNum','objectNum',
            'objSequenceNum','initParamNum','paramNum','keyNum','instanceNum','flowNum','flowProcessNum',
            'flowInputNum','flowSwitchNum','flowFunctionNum','actionNum','inputConditionNum','switchConditionNum',
            'switchOperatorNum','variableNum','textureNum','fontNum','fontFilterNum','messageNum','guiResourceNum',
            'generalResourceNum','cameraSettingNum','instExeParamNum','vertexBufferSize','optionBitFlag',
            'viewW','viewH']
H_OFFS = ['animation','sequence','object','objSequence','initParam','param','instance','flow','flowProcess',
          'flowInput','flowSwitch','flowFunction','action','inputCondition','switchOperator','switchCondition',
          'variable','texture','font','fontFilter','message','guiResource','generalResource','cameraSetting',
          'string','key','kv8','kv32','kv128','extendData','instExeParam','vertex']

TABLES = [  # name, count field, entry size
    ('animation', 'animationNum', 32), ('sequence', 'sequenceNum', 16), ('object', 'objectNum', 56),
    ('objSequence', 'objSequenceNum', 24), ('initParam', 'initParamNum', 32), ('param', 'paramNum', 40),
    ('instance', 'instanceNum', 56), ('flow', 'flowNum', 32), ('flowProcess', 'flowProcessNum', 48),
    ('texture', 'textureNum', 64), ('message', 'messageNum', 12), ('guiResource', 'guiResourceNum', 12),
    ('generalResource', 'generalResourceNum', 24), ('key', 'keyNum', 16),
]

class Gui:
    def __init__(self, d):
        self.d = d
        assert d[:4] == b'GUI\0'
        self.version, self.fileSize, self.attr = struct.unpack_from('<III', d, 4)
        self.date = d[16:24]
        vals = struct.unpack_from('<34I', d, 24)
        self.h = dict(zip(H_COUNTS, vals))
        offs = struct.unpack_from('<32Q', d, 168)
        self.o = dict(zip(H_OFFS, offs))
        self.t = {}
        for name, cnt, size in TABLES:
            n = self.h[cnt]; base = self.o[name]
            self.t[name] = [bytearray(d[base + i*size: base + (i+1)*size]) for i in range(n)]
        # raw blobs between known sections (fontFilter variable; pools)
        self.blobs = {}

    def s(self, off):
        a = self.o['string'] + off
        return self.d[a:self.d.index(b'\0', a)].decode('ascii', 'replace')

    # --- entry field helpers ---
    def obj(self, i):
        e = self.t['object'][i]
        ID, ipn, apn, nxt, chd, name, typ, ipi, osi, ext = struct.unpack_from('<IBBxxiiI4xI4xI4xI4xi', e)
        return dict(ID=ID, ipn=ipn, apn=apn, next=nxt, child=chd, name=self.s(name), type=typ, ipi=ipi, osi=osi, ext=ext)
    def anim(self, i):
        e = self.t['animation'][i]
        ID, on, sn, dn, apn, root, name, si = struct.unpack_from('<IHHHHII4xI', e)
        return dict(ID=ID, objNum=on, seqNum=sn, drawNum=dn, apn=apn, root=root, name=self.s(name), seqIdx=si)
    def seq(self, i):
        ID, fc, name = struct.unpack_from('<III', self.t['sequence'][i])
        return dict(ID=ID, frames=fc, name=self.s(name))
    def oseq(self, i):
        attr, ipn, pn, ls, fc, ipi, pi = struct.unpack_from('<HBBhhI4xI', self.t['objSequence'][i])
        return dict(attr=attr, ipn=ipn, pn=pn, loop=ls, frames=fc, ipi=ipi, pi=pi)
    def param(self, i):
        e = self.t['param'][i]
        typ, vc = e[8], e[9]
        parent, name, ki, vo = struct.unpack_from('<II4xI4xI', e, 12)
        return dict(type=typ, vc=vc, parent=parent, name=self.s(name), ki=ki, vo=vo)
    def initparam(self, i):
        e = self.t['initParam'][i]
        typ, use = e[8], e[9]
        name, vo = struct.unpack_from('<I4xI', e, 16)
        return dict(type=typ, use=use, name=self.s(name), vo=vo)
    def key(self, i):
        data, curve = struct.unpack_from('<II', self.t['key'][i])
        return dict(frame=data & 0xFFFFFF, mode=data >> 24, curve=curve)
    def values(self, typ, vo, n):
        if vo == 0xFFFFFFFF: return []
        if typ in (3, 17, 18):
            return list(self.d[self.o['kv8'] + vo: self.o['kv8'] + vo + n])
        if typ == 4:
            return [struct.unpack_from('<4f', self.d, self.o['kv128'] + vo + 16*k) for k in range(n)]
        if typ in (2, 15):
            return list(struct.unpack_from('<%df' % n, self.d, self.o['kv32'] + vo))
        if typ == 6:
            return [self.s(struct.unpack_from('<q', self.d, self.o['kv32'] + vo + 8*k)[0]) for k in range(n)]
        return list(struct.unpack_from('<%dI' % n, self.d, self.o['kv32'] + vo))

if __name__ == '__main__':
    g = Gui(open(sys.argv[1], 'rb').read())
    print('version', g.version, 'counts', {k: v for k, v in g.h.items() if v})
    print('offsets', {k: hex(v) for k, v in g.o.items() if v})

def dump_tree(g, out):
    for a in range(g.h['animationNum']):
        A = g.anim(a)
        seqs = [g.seq(A['seqIdx'] + k) for k in range(A['seqNum'])]
        out.write('ANIM %d %s root=%d objs=%d seqs=%d [%s]\n' % (a, A['name'], A['root'], A['objNum'], A['seqNum'],
                  ', '.join('%X:%s/%d' % (s['ID'], s['name'], s['frames']) for s in seqs)))
    for i in range(g.h['objectNum']):
        O = g.obj(i)
        out.write('OBJ %3d id=%d %-24s type=%08X next=%d child=%d ipi=%d/%d osi=%d apn=%d\n' % (
            i, O['ID'], O['name'], O['type'], O['next'], O['child'], O['ipi'], O['ipn'], O['osi'], O['apn']))
    for i in range(g.h['instanceNum']):
        e = g.t['instance'][i]
        ID, attr, nxt, chd, ipn, name, typ, ipi, ext = struct.unpack_from('<IIiiI4xI4xI4xI4xi', e)
        out.write('INST %d id=%d %s type=%08X next=%d child=%d ipi=%d/%d ext=%d\n' % (i, ID, g.s(name), typ, nxt, chd, ipi, ipn, ext))

def dump_obj(g, i, seqcount, out):
    O = g.obj(i)
    out.write('== OBJ %d %s\n' % (i, O['name']))
    for k in range(O['ipn']):
        P = g.initparam(O['ipi'] + k)
        out.write('   init %-20s t=%d %s\n' % (P['name'], P['type'], [P['vo']] if P['type'] in (17, 18) else g.values(P['type'], P['vo'], 1)))
    for s in range(seqcount):
        S = g.oseq(O['osi'] + s)
        line = '   seq%-2d attr=%X frames=%d loop=%d ip=%d/%d p=%d/%d' % (s, S['attr'], S['frames'], S['loop'], S['ipi'], S['ipn'], S['pi'], S['pn'])
        out.write(line + '\n')
        for k in range(S['ipn']):
            P = g.initparam(S['ipi'] + k)
            out.write('      i %-18s t=%d %s\n' % (P['name'], P['type'], g.values(P['type'], P['vo'], 1)))
        for k in range(S['pn']):
            P = g.param(S['pi'] + k)
            keys = [g.key(P['ki'] + j) for j in range(P['vc'])]
            vals = g.values(P['type'], P['vo'], P['vc'])
            out.write('      p %-18s t=%d ki=%d %s\n' % (P['name'], P['type'], P['ki'],
                      ' '.join('f%d/m%d=%s' % (kk['frame'], kk['mode'], (tuple(round(x, 2) for x in v) if isinstance(v, tuple) else (round(v, 3) if isinstance(v, float) else v))) for kk, v in zip(keys, vals))))
