"""Extract InstallShield 3 archives (.Z, signature 13 5D 65 8C), which store PKWARE DCL streams.

    python3 tools/install/is3.py <archive.z> [outdir]
"""
import os, struct, sys

_LIT = (11, 124, 8, 7, 28, 7, 188, 13, 76, 4, 10, 8, 12, 10, 12, 10, 8, 23, 8,
        9, 7, 6, 7, 8, 7, 6, 55, 8, 23, 24, 12, 11, 7, 9, 11, 12, 6, 7, 22, 5,
        7, 24, 6, 11, 9, 6, 7, 22, 7, 11, 38, 7, 9, 8, 25, 11, 8, 11, 9, 12,
        8, 12, 5, 38, 5, 38, 5, 11, 7, 5, 6, 21, 6, 10, 53, 8, 7, 24, 10, 27,
        44, 253, 253, 253, 252, 252, 252, 13, 12, 45, 12, 45, 12, 61, 12, 45,
        44, 173)
_LEN = (2, 35, 36, 53, 38, 23)
_DIST = (2, 20, 53, 230, 247, 151, 248)
_BASE = (3, 2, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264)
_EXTRA = (0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8)


def _table(rep):
    """Flat lookup table indexed by the next `bits` stream bits -> (symbol, length)."""
    lens = []
    for r in rep:
        lens += [r & 15] * ((r >> 4) + 1)
    bits = max(lens)
    tab = [None] * (1 << bits)
    code = 0
    for n in range(1, bits + 1):
        for sym, l in enumerate(lens):
            if l != n:
                continue
            idx = 0
            for i in range(n):  # codes are stored inverted, most significant bit first
                idx |= (((code >> (n - 1 - i)) & 1) ^ 1) << i
            for j in range(idx, 1 << bits, 1 << n):
                tab[j] = (sym, n)
            code += 1
        code <<= 1
    return tab, (1 << bits) - 1


_tabs = {}


def explode(src):
    if not _tabs:
        _tabs.update(lit=_table(_LIT), len=_table(_LEN), dist=_table(_DIST))
    (lt, lm), (nt, nm), (dt, dm) = _tabs['lit'], _tabs['len'], _tabs['dist']
    coded, dbits = src[0], src[1]
    if coded > 1 or not 4 <= dbits <= 6:
        raise ValueError('bad DCL stream')
    d = bytes(src[2:]) + b'\0' * 8
    end = (len(src) - 2) * 8
    out = bytearray()
    pos = 0
    fr = int.from_bytes
    while True:
        i = pos >> 3
        buf = fr(d[i:i + 6], 'little') >> (pos & 7)
        if pos > end:
            raise ValueError('truncated DCL stream')
        if buf & 1:
            s, n = nt[(buf >> 1) & nm]
            buf >>= n + 1
            used = n + 1
            e = _EXTRA[s]
            ln = _BASE[s] + (buf & ((1 << e) - 1))
            buf >>= e
            used += e
            if ln == 519:
                return bytes(out)
            s, n = dt[buf & dm]
            buf >>= n
            e = 2 if ln == 2 else dbits
            dist = (s << e) + (buf & ((1 << e) - 1)) + 1
            pos += used + n + e
            st = len(out) - dist
            if st < 0:
                raise ValueError('bad DCL distance')
            if dist >= ln:
                out += out[st:st + ln]
            else:
                chunk = out[st:]
                out += (chunk * (ln // dist + 1))[:ln]
        elif coded:
            s, n = lt[(buf >> 1) & lm]
            out.append(s)
            pos += n + 1
        else:
            out.append((buf >> 1) & 255)
            pos += 9


def entries(b):
    """Yield (path, size, csize, offset) for each file."""
    if b[:4] != b'\x13\x5d\x65\x8c':
        raise ValueError('not an InstallShield 3 archive')
    dp = struct.unpack_from('<I', b, 41)[0]
    nd, fp = struct.unpack_from('<HI', b, 49)
    for _ in range(nd):
        nf, cl = struct.unpack_from('<HH', b, dp)
        nl = struct.unpack_from('<H', b, dp + 4)[0]
        d = b[dp + 6:dp + 6 + nl].decode('cp1252', 'replace').replace('\\', '/').strip('/')
        dp += cl
        for _ in range(nf):
            size, csize, off = struct.unpack_from('<III', b, fp + 3)
            cl = struct.unpack_from('<H', b, fp + 23)[0]
            nl = b[fp + 29]
            n = b[fp + 30:fp + 30 + nl].decode('cp1252', 'replace')
            fp += cl
            p = d + '/' + n if d else n
            if any(c in ('', '.', '..') for c in p.split('/')):
                raise ValueError('unsafe path ' + p)
            yield p, size, csize, off


def extract(b, outdir, want=None):
    for p, size, csize, off in entries(b):
        if want and not want(p):
            continue
        data = explode(b[off:off + csize]) if csize else b''
        if len(data) != size:
            raise ValueError(f'{p}: size mismatch')
        dst = os.path.join(outdir, p)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, 'wb') as f:
            f.write(data)


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    blob = open(sys.argv[1], 'rb').read()
    if len(sys.argv) > 2:
        extract(blob, sys.argv[2])
    else:
        for p, size, _, _ in entries(blob):
            print(f'{size:>11} {p}')
