#!/usr/bin/env python3
"""Dump a Windows 9x registry hive (CREG) as: key<TAB>name<TAB>type<TAB>hexdata"""
import struct, sys

def dump(path, root):
    d = open(path, 'rb').read()
    assert d[:4] == b'CREG'
    rgdb_off = struct.unpack_from('<I', d, 8)[0]
    nblocks = struct.unpack_from('<H', d, 0x10)[0]
    recs = {}
    off = rgdb_off
    for b in range(nblocks):
        assert d[off:off+4] == b'RGDB', d[off:off+4]
        size = struct.unpack_from('<I', d, off+4)[0]
        p = off + 0x20
        while p + 20 <= off + size:
            rsz, rid, used, nlen, nval = struct.unpack_from('<IIIHH', d, p)
            if rsz < 20: break
            if rid != 0xffffffff and used:
                name = d[p+20:p+20+nlen].decode('latin1')
                q = p + 20 + nlen; vals = []
                for _ in range(nval):
                    t, _, vl, dl = struct.unpack_from('<IIHH', d, q)
                    vn = d[q+12:q+12+vl].decode('latin1'); vd = d[q+12+vl:q+12+vl+dl]
                    vals.append((vn, t, vd)); q += 12 + vl + dl
                recs[rid] = (name, vals)
            p += rsz
        off += size
    base = 0x20
    assert d[base:base+4] == b'RGKN'
    def walk(o, prefix):
        while o != 0xffffffff:
            _, _, _, parent, child, nxt, rid = struct.unpack_from('<IIIIIII', d, base+o)
            name, vals = recs.get(rid, ('?', []))
            key = prefix + '\\' + name
            yield key, None
            for v in vals: yield key, v
            if child != 0xffffffff: yield from walk(child, key)
            o = nxt
    child = struct.unpack_from('<I', d, base+0x20+0x10)[0]
    yield from walk(child, root)

if __name__ == '__main__':
    for key, v in dump(sys.argv[1], sys.argv[2]):
        if v is None: print(f'{key}\t\t0\t')
        else: print(f'{key}\t{v[0]}\t{v[1]}\t{v[2].hex()}')
