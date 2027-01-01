"""Read the data track of an ISO 9660 disc image (.iso, .cue/.bin, .mds/.mdf, raw .bin/.img).

    python3 tools/install/disc.py info <image>
    python3 tools/install/disc.py ls <image>
    python3 tools/install/disc.py extract <image> <outdir> [path ...]
"""
import os, re, struct, sys


def ci_join(d, name):
    p = os.path.join(d, name)
    if os.path.exists(p):
        return p
    for n in os.listdir(d or '.'):
        if n.lower() == name.lower():
            return os.path.join(d, n)
    return p


def safe(name):
    return name not in ('', '.', '..') and '/' not in name and '\0' not in name


class Disc:
    def __init__(self, path):
        self.path = path
        self.audio = 0
        self.tracks = 1
        self.base = 0
        d, ext = os.path.dirname(path), os.path.splitext(path)[1].lower()
        img = path
        if ext == '.cue':
            img = None
            self.tracks = 0
            cur = None
            for line in open(path, encoding='latin-1'):
                m = re.match(r'\s*FILE\s+(?:"(.*)"|(\S+))', line, re.I)
                if m:
                    cur = m.group(1) or m.group(2)
                    continue
                m = re.match(r'\s*TRACK\s+\d+\s+(\S+)', line, re.I)
                if m:
                    self.tracks += 1
                    if m.group(1).upper() == 'AUDIO':
                        self.audio += 1
                    elif img is None:
                        img = cur if os.path.isabs(cur) else ci_join(d, cur)
            if img is None:
                raise ValueError('no data track in ' + path)
        elif ext == '.mds':
            b = open(path, 'rb').read()
            img = ci_join(d, os.path.basename(path)[:-4] + '.mdf')
            so = struct.unpack_from('<I', b, 0x50)[0]
            to = struct.unpack_from('<I', b, so + 0x14)[0]
            self.tracks = 0
            for i in range(b[so + 0xa]):
                t = to + i * 80
                if b[t + 4] > 99:
                    continue
                self.tracks += 1
                if b[t] & 0xf == 9:
                    self.audio += 1
                elif self.tracks == 1:
                    self.base = struct.unpack_from('<Q', b, t + 0x28)[0]
        elif ext == '.ccd':
            img = ci_join(d, os.path.basename(path)[:-4] + '.img')
        self.f = open(img, 'rb')
        for ss, off in ((2048, 0), (2352, 16), (2352, 24), (2448, 16), (2448, 24), (2336, 8)):
            self.ss, self.off = ss, off
            vd = self.read(16, 2048)
            if vd[1:6] == b'CD001' and vd[0] == 1:
                break
        else:
            raise ValueError('not an ISO 9660 image: ' + path)
        self.label = vd[40:72].decode('latin-1').rstrip(' \0')
        self.publisher = vd[318:446].decode('latin-1').strip(' \0')
        self.preparer = vd[446:574].decode('latin-1').strip(' \0')
        self.app = vd[574:702].decode('latin-1').strip(' \0')
        self.created = vd[813:821].decode('latin-1')
        self.joliet = False
        use = vd
        for s in range(17, 32):
            v = self.read(s, 2048)
            if len(v) < 2048 or v[0] == 255:
                break
            if v[0] == 2 and v[88] == 0x25:
                use, self.joliet = v, True
                jl = v[40:72].decode('utf-16-be', 'replace').split('\0')[0].rstrip(' ')
                if jl:
                    self.label = jl
        self.files = {}   # lowercase path -> (path, lba, size)
        self.dirs = {}
        self._walk('', *self._ext(use[156:190]), 0)

    @staticmethod
    def _ext(e):
        return struct.unpack_from('<I', e, 2)[0], struct.unpack_from('<I', e, 10)[0]

    def read(self, lba, n):
        if self.ss == 2048:
            self.f.seek(self.base + lba * 2048)
            return self.f.read(n)
        cnt = (n + 2047) // 2048
        self.f.seek(self.base + lba * self.ss)
        raw = self.f.read(cnt * self.ss)
        ss, o = self.ss, self.off
        return b''.join(raw[i + o:i + o + 2048] for i in range(0, len(raw), ss))[:n]

    def _walk(self, prefix, lba, size, depth):
        b = self.read(lba, size)
        i = 0
        while i < len(b):
            l = b[i]
            if not l:
                i = (i // 2048 + 1) * 2048
                continue
            e = b[i:i + l]
            i += l
            nl = e[32]
            if (nl == 1 and e[33] <= 1) or e[25] & 4:
                continue
            raw = e[33:33 + nl]
            n = raw.decode('utf-16-be', 'replace') if self.joliet else raw.decode('latin-1')
            n = n.split(';')[0]
            if n.endswith('.'):
                n = n[:-1]
            if not safe(n):
                continue
            p = prefix + n
            fl, fs = self._ext(e)
            if e[25] & 2:
                self.dirs[p.lower()] = p
                if depth < 16:
                    self._walk(p + '/', fl, fs, depth + 1)
            else:
                self.files[p.lower()] = (p, fl, fs)

    def chunks(self, key):
        _, lba, size = self.files[key.lower()]
        while size > 0:
            n = min(size, 4 << 20)
            c = self.read(lba, n)
            if len(c) < n:
                raise IOError('truncated image reading ' + key)
            yield c
            lba += n // 2048
            size -= n

    def get(self, key, limit=None):
        _, lba, size = self.files[key.lower()]
        return self.read(lba, size if limit is None else min(size, limit))

    def extract(self, key, dst):
        os.makedirs(os.path.dirname(dst) or '.', exist_ok=True)
        with open(dst, 'wb') as o:
            for c in self.chunks(key):
                o.write(c)


if __name__ == '__main__':
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    cmd, disc = sys.argv[1], Disc(sys.argv[2])
    if cmd == 'info':
        print(f'label={disc.label}\ncreated={disc.created}\ntracks={disc.tracks} audio={disc.audio}\n'
              f'sector={disc.ss} joliet={disc.joliet}\npublisher={disc.publisher}\npreparer={disc.preparer}\napp={disc.app}')
    elif cmd == 'ls':
        for p, _, s in sorted(disc.files.values()):
            print(f'{s:>11} {p}')
    elif cmd == 'extract':
        out, want = sys.argv[3], [w.lower().strip('/') for w in sys.argv[4:]]
        for k, (p, _, _) in disc.files.items():
            if not want or any(k == w or k.startswith(w + '/') for w in want):
                disc.extract(k, os.path.join(out, p))
    else:
        sys.exit(__doc__)
