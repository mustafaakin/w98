#!/usr/bin/env python3
# Builds fixture packages for tests/pack/test.cpp.
import os, struct, sys, zipfile, zlib
out = sys.argv[1]

def iso(label, files):
    """Minimal ISO 9660 image with files in the root."""
    def both32(v): return struct.pack('<I', v) + struct.pack('>I', v)
    def both16(v): return struct.pack('<H', v) + struct.pack('>H', v)
    def rec(name, lba, size, d=False):
        r = bytes(2) + both32(lba) + both32(size) + bytes(7) + bytes([2 if d else 0, 0, 0]) + both16(1) + bytes([len(name)]) + name
        if len(r) % 2: r += b'\0'
        return bytes([len(r)]) + r[1:]
    lba = 19; root = rec(b'\0', 18, 2048, True) + rec(b'\1', 18, 2048, True); body = b''
    for n, d in files.items():
        root += rec(n.encode() + b';1', lba, len(d))
        pad = d + bytes(-len(d) % 2048); body += pad; lba += len(pad) // 2048
    vd = bytearray(2048); vd[0:7] = b'\1CD001\1'; vd[40:72] = label.encode().ljust(32)
    vd[80:88] = both32(lba); vd[156:190] = rec(b'\0', 18, 2048, True)
    end = b'\xffCD001\1'.ljust(2048, b'\0')
    return bytes(16 * 2048) + bytes(vd) + end + root.ljust(2048, b'\0') + body

def raw(img):
    return b''.join(b'\0' + b'\xff' * 10 + b'\0\0\2\0\1' + img[i:i + 2048] + bytes(288) for i in range(0, len(img), 2048))

INI = 'id=Test Game!\ntitle=Test\nexe=D:\\Game\\game.exe\nreg=HKLM\\Software\\T|a|b\n'
BIG = bytes(range(256)) * (18 * 4096)   # 18 MB, goes to a scratch file when deflated
SMALL = b'hello world ' * 100
img = iso('TESTDISC', {'README.TXT': b'from the disc'})

def common(z, pre='', mode=zipfile.ZIP_DEFLATED):
    z.writestr(pre + 'game.ini', INI, mode)
    z.writestr(pre + 'registry.tsv', 'HKLM\\Software\\T\ta\t1\t6200\n', mode)
    z.writestr(pre + 'D/Game/game.exe', b'MZ' + bytes(100), zipfile.ZIP_STORED)
    z.writestr(pre + 'D/Game/Small.txt', SMALL, mode)
    z.writestr(pre + 'D/Game/stored.bin', SMALL, zipfile.ZIP_STORED)
    z.writestr(pre + 'D/Game/empty.dat', b'', mode)
    z.writestr(pre + 'D/Game/caf\u00e9.txt', b'x', mode)
    z.writestr(pre + 'D/Game/Saves/', b'')
    z.writestr(pre + 'D/Game/../../evil', b'x')
    z.writestr(pre + 'C/WINDOWS/t.ini', '[a]\r\nb=1\r\n', mode)

with zipfile.ZipFile(out + '/basic.w98', 'w') as z:
    common(z); z.writestr('disc/t.iso', img, zipfile.ZIP_STORED)

with zipfile.ZipFile(out + '/cue.w98', 'w') as z:
    common(z, 'Wrapper/')
    z.writestr('Wrapper/disc/t.cue', 'FILE "C:\\rips\\T1.BIN" BINARY\n TRACK 01 MODE1/2352\n  INDEX 01 00:00:00\nFILE "t2.bin" BINARY\n TRACK 02 AUDIO\n  INDEX 01 00:00:00\n', zipfile.ZIP_DEFLATED)
    z.writestr('Wrapper/disc/t1.bin', raw(img))
    z.writestr('Wrapper/disc/t2.bin', b'\x11' * 2352 * 10)

with zipfile.ZipFile(out + '/big.w98', 'w', zipfile.ZIP_DEFLATED) as z:
    common(z); z.writestr('D/Game/big.bin', BIG); z.writestr('disc/t.iso', img)

# zip64 records, forced by lowering the limits.
zipfile.ZIP64_LIMIT = 100; zipfile.ZIP_FILECOUNT_LIMIT = 2
with zipfile.ZipFile(out + '/z64.w98', 'w') as z:
    common(z)
    with z.open('disc/t.iso', 'w', force_zip64=True) as f: f.write(img)
zipfile.ZIP64_LIMIT = (1 << 31) - 1; zipfile.ZIP_FILECOUNT_LIMIT = 65535

# A real >4 GB offset, as a sparse file: one entry placed past 4 GiB.
def far(path):
    base = (4 << 30) + 4096
    ents = [('game.ini', INI.encode()), ('D/Game/game.exe', b'MZfar')]
    with open(path, 'wb') as f:
        f.seek(base); cd = b''
        for n, d in ents:
            n = n.encode(); off = f.tell(); c = zlib.crc32(d)
            f.write(struct.pack('<IHHHHHIIIHH', 0x04034b50, 45, 0, 0, 0, 0, c, len(d), len(d), len(n), 0) + n + d)
            x = struct.pack('<HHQQQ', 1, 24, len(d), len(d), off)
            cd += struct.pack('<IHHHHHHIIIHHHHHII', 0x02014b50, 45, 45, 0, 0, 0, 0, c, 0xffffffff, 0xffffffff, len(n), len(x), 0, 0, 0, 0, 0xffffffff) + n + x
        co = f.tell(); f.write(cd); e = f.tell()
        f.write(struct.pack('<IQHHIIQQQQ', 0x06064b50, 44, 45, 45, 0, 0, 2, 2, len(cd), co))
        f.write(struct.pack('<IIQI', 0x07064b50, 0, e, 1))
        f.write(struct.pack('<IHHHHIIH', 0x06054b50, 0, 0, 0xffff, 0xffff, 0xffffffff, 0xffffffff, 0))
far(out + '/far.w98')

# Damaged deflate stream.
b = bytearray(open(out + '/basic.w98', 'rb').read())
i = zipfile.ZipFile(out + '/basic.w98').getinfo('D/Game/Small.txt')
b[i.header_offset + 30 + len(i.filename) + 4] ^= 0xff
open(out + '/bad.w98', 'wb').write(b)
open(out + '/cut.w98', 'wb').write(b[:len(b) // 2])
with zipfile.ZipFile(out + '/noini.w98', 'w') as z: z.writestr('a.txt', 'a')

# DOS package without exe= or dosroot=.
with zipfile.ZipFile(out + '/dos.w98', 'w') as z:
    z.writestr('game.ini', 'id=test-game\ndos=1\ndosrun=GO.BAT\ndoscd=media/t.iso\n')
    z.writestr('dos/GO.BAT', 'copy D:\\README.TXT C:\\OUT.TXT\r\ndel OLD.TXT\r\n')
    z.writestr('dos/OLD.TXT', SMALL, zipfile.ZIP_DEFLATED)
    z.writestr('media/t.iso', img, zipfile.ZIP_STORED)
    z.writestr('disc/other.iso', iso('OTHER', {}))
