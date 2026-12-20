# CPS2 program disassembly helper (offline).
#   The collection's IBIS package stores the 68000 program byte-swapped; the lower 4 MB is the arcade's encrypted
#   program, the upper 4 MB holds the DECRYPTED opcodes for 0x000000-0x0FFFFF (+0x400000) and a plain copy of the
#   data (0x100000-0x3FFFFF == 0x500000-0x7FFFFF). Code fetches -> +0x400000, data reads -> the address itself.
#   cps2dis.py <set> <addr hex> [count]          disassemble from a 68000 address
#   cps2dis.py <set> refs <value hex>            code addresses whose instruction words contain a 32-bit value
import os, sys, struct
import capstone
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import cps2gfx

_cache = {}
def program(rom):
    if rom not in _cache:
        p = cps2gfx.package(rom)[0]
        b = bytearray(len(p)); b[0::2] = p[1::2]; b[1::2] = p[0::2]
        _cache[rom] = bytes(b)
    return _cache[rom]

def code_bytes(rom):   # 1 MB decrypted opcode space, 68000 address = index
    return program(rom)[0x400000:0x500000]

def data_u16(rom, a): return struct.unpack_from(">H", program(rom), a)[0]
def data_u32(rom, a): return struct.unpack_from(">I", program(rom), a)[0]

def disasm(rom, addr, count=40):
    md = capstone.Cs(capstone.CS_ARCH_M68K, capstone.CS_MODE_BIG_ENDIAN | capstone.CS_MODE_M68K_000)
    c = code_bytes(rom)
    out = []
    for ins in md.disasm(c[addr:addr + count * 10], addr):
        out.append("%06X  %-24s %s %s" % (ins.address, ins.bytes.hex(), ins.mnemonic, ins.op_str))
        if len(out) >= count: break
    return out

if __name__ == "__main__":
    rom = sys.argv[1]
    if sys.argv[2] == "refs":
        v = struct.pack(">I", int(sys.argv[3], 16)); c = code_bytes(rom); i = c.find(v)
        while i >= 0:
            print("%06X" % i); i = c.find(v, i + 1)
    else:
        print("\n".join(disasm(rom, int(sys.argv[2], 16), int(sys.argv[3]) if len(sys.argv) > 3 else 40)))
