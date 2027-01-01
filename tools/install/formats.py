"""Small extractors for installer formats that have no ready-made command line tool."""
import os, re, struct, zlib

U32 = lambda b, o: struct.unpack_from('<I', b, o)[0]
U16 = lambda b, o: struct.unpack_from('<H', b, o)[0]
SZDD = b'SZDD\x88\xf0\x27\x33'


def check(path):
    path = path.replace('\\', '/').strip('/')
    if any(c in ('', '.', '..') or ':' in c for c in path.split('/')):
        raise ValueError('unsafe path in archive: ' + path)
    return path


def put(root, rel, data):
    dst = os.path.join(root, check(rel))
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    with open(dst, 'wb') as f:
        f.write(data)


def unszdd(d):
    """Microsoft COMPRESS (SZDD) decompression."""
    if d[:8] != SZDD:
        raise ValueError('not an SZDD stream')
    n = U32(d, 10)
    w = bytearray(b' ' * 4096)
    p, i, out = 4080, 14, bytearray()
    while len(out) < n and i < len(d):
        f = d[i]; i += 1
        for b in range(8):
            if len(out) >= n or i >= len(d):
                break
            if f >> b & 1:
                c = d[i]; i += 1
                out.append(c); w[p] = c; p = (p + 1) & 4095
            else:
                s = d[i] | (d[i + 1] & 0xF0) << 4
                k = (d[i + 1] & 15) + 3; i += 2
                for _ in range(k):
                    c = w[s & 4095]; s += 1
                    out.append(c); w[p] = c; p = (p + 1) & 4095
    if len(out) < n:
        raise ValueError('truncated SZDD stream')
    return bytes(out[:n])


class PE:
    def __init__(self, d):
        self.d = d
        pe = U32(d, 0x3c)
        if d[:2] != b'MZ' or d[pe:pe + 4] != b'PE\0\0':
            raise ValueError('not a PE file')
        self.opt = pe + 24
        s0 = self.opt + U16(d, pe + 20)
        self.secs = [struct.unpack_from('<IIII', d, s0 + 40 * i + 8) for i in range(U16(d, pe + 6))]

    def off(self, rva):
        for vs, va, rs, rp in self.secs:
            if va <= rva < va + max(vs, rs):
                return rva - va + rp
        raise ValueError('bad RVA')

    def export_name(self):
        rva = U32(self.d, self.opt + 96)
        if not rva:
            return ''
        o = self.off(U32(self.d, self.off(rva) + 12))
        return self.d[o:self.d.index(b'\0', o)].decode('latin-1')

    def resources(self, rtype):
        """{id: bytes} for one numeric resource type."""
        d, base = self.d, self.off(U32(self.d, self.opt + 112))

        def ents(o):
            n = U16(d, base + o + 12) + U16(d, base + o + 14)
            return [struct.unpack_from('<II', d, base + o + 16 + 8 * i) for i in range(n)]
        out = {}
        for t, o in ents(0):
            if t != rtype:
                continue
            for rid, o2 in ents(o & 0x7fffffff):
                _, o3 = ents(o2 & 0x7fffffff)[0]
                rva, size = struct.unpack_from('<II', d, base + o3)
                a = self.off(rva)
                out[rid] = d[a:a + size]
        return out


def quicktime2(blob, outdir):
    """QuickTime for Windows 2.x QT32.EXE: SZDD files split over 30 KB resources of type 256."""
    res = PE(blob).resources(256)
    files, cur = [], b''
    for rid in sorted(res):
        if res[rid][:8] == SZDD and cur:
            files.append(cur); cur = b''
        cur += res[rid]
    if cur:
        files.append(cur)
    n = 0
    for f in files:
        data = unszdd(f)
        try:
            name = PE(data).export_name()
        except (ValueError, struct.error):
            continue
        if name.lower().endswith(('.dll', '.qtc', '.q32')):
            put(outdir, os.path.basename(name).upper(), data); n += 1
    if not n:
        raise ValueError('no QuickTime components found')


def beetle(path, outdir):
    """Xpiral's install.dat (Beetle Crazy Cup): an uncompressed directory and file table."""
    with open(path, 'rb') as f:
        nd, nf = struct.unpack('<II', f.read(8))
        if nd > 1000 or nf > 10000:
            raise ValueError('not a Beetle install.dat')
        name = lambda b: b.split(b'\0')[0].decode('cp1252')
        dirs = {0: ''}
        for i in range(1, nd + 1):
            e = f.read(132)
            dirs[i] = dirs[U32(e, 0)] + name(e[4:]) + '/'
            os.makedirs(os.path.join(outdir, check(dirs[i])), exist_ok=True)
        ents = [f.read(152) for _ in range(nf)]
        for e in ents:
            rel = check(dirs[U32(e, 0)] + name(e[4:132]))
            off, size = struct.unpack_from('<II', e, 132)
            f.seek(off)
            with open(os.path.join(outdir, rel), 'wb') as o:
                while size:
                    c = f.read(min(size, 4 << 20))
                    if not c:
                        raise ValueError('truncated install.dat')
                    o.write(c); size -= len(c)


def inno3(blob, outdir, names):
    """Inno Setup 3.x stores each file as its own zlib stream after a 'zlb\\x1a' marker.
    `names` lists the files in stream order; '-' skips one."""
    if b'Inno Setup Setup Data (3.' not in blob:
        raise ValueError('not an Inno Setup 3 installer')
    i = pos = 0
    while i < len(names):
        pos = blob.find(b'zlb\x1a', pos)
        if pos < 0:
            raise ValueError('fewer files than expected in the installer')
        z = zlib.decompressobj()
        data = z.decompress(blob[pos + 4:])
        pos = len(blob) - len(z.unused_data)
        if names[i] != '-':
            put(outdir, names[i], data)
        i += 1
