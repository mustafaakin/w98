#!/bin/bash
# Media integration test. Runs the real runtime with a tiny generated PE that calls the
# self test in src/media/selftest.cpp. Usage: BIN=build/w98 tests/media/run.sh [extra media files...]
# Decoded frames are left in $OUT for inspection.
set -e
cd "$(dirname "$0")/../.."
BIN=${BIN:-build/w98}
tests/metal.sh || { echo "media tests skipped: no Metal device"; exit 0; }
for t in ffmpeg python3; do command -v $t >/dev/null || { echo "media tests skipped: $t not found"; exit 0; }; done
enc=$(ffmpeg -hide_banner -encoders 2>/dev/null)
for c in mpeg1video mp2 cinepak adpcm_ima_wav msvideo1 adpcm_ms msrle; do
    grep -qw "$c" <<<"$enc" || { echo "media tests skipped: this ffmpeg has no $c encoder"; exit 0; }
done
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT/saves/D/t"
T=$OUT/saves/D/t
python3 - "$T/t.exe" <<'PY'
import struct,sys
# One-section PE: call [W98MediaTest]; ret
img=bytearray(0x1000); B=0x400000; R=0x1000
img[0:7]=b'\xff\x15'+struct.pack('<I',B+R+0x140)+b'\xc3'
struct.pack_into('<5I',img,0x100,R+0x140,0,0,R+0x180,R+0x140)
struct.pack_into('<I',img,0x140,R+0x190)
img[0x180:0x18a]=b'winmm.dll\0'
img[0x192:0x19f]=b'W98MediaTest\0'
h=bytearray(0x200); h[0:2]=b'MZ'; struct.pack_into('<I',h,0x3c,0x40); h[0x40:0x44]=b'PE\0\0'
struct.pack_into('<HHIIIHH',h,0x44,0x14c,1,0,0,0,0xe0,0x103)
o=0x58
struct.pack_into('<H',h,o,0x10b); struct.pack_into('<III',h,o+16,R,R,R)
struct.pack_into('<III',h,o+28,B,0x1000,0x200); struct.pack_into('<H',h,o+48,4)
struct.pack_into('<II',h,o+56,0x2000,0x200); struct.pack_into('<H',h,o+68,2)
struct.pack_into('<IIII',h,o+72,0x100000,0x1000,0x100000,0x1000); struct.pack_into('<I',h,o+92,16)
struct.pack_into('<II',h,o+104,R+0x100,40)
struct.pack_into('<8sIIIIIIHHI',h,o+0xe0,b'.text',0x1000,R,0x1000,0x200,0,0,0,0,0xe0000060)
open(sys.argv[1],'wb').write(h+img)
PY
src="-f lavfi -i testsrc2=size=160x120:rate=15:duration=2"
snd="-f lavfi -i sine=frequency=440:sample_rate=44100:duration=2"
ff() { ffmpeg -loglevel error -y "$@"; }
ff $src $snd -r 25 -c:v mpeg1video -g 10 -bf 2 -c:a mp2 -f mpeg "$T/a.mpg"
ff $src -r 25 -c:v mpeg1video -g 10 -f mpeg1video "$T/b.m1v"
ff $src $snd -c:v cinepak -c:a adpcm_ima_wav "$T/cvid.avi"
ff $src $snd -c:v msvideo1 -c:a adpcm_ms "$T/msvc.avi"
ff $src -vf format=pal8 -c:v msrle "$T/rle.avi"
ff $src -c:v rawvideo -pix_fmt bgr24 "$T/raw.avi"
args='D:\t\a.mpg|D:\t\b.m1v|D:\t\cvid.avi|D:\t\msvc.avi|D:\t\rle.avi|D:\t\raw.avi'
for f in "$@"; do cp "$f" "$T/"; args="D:\\t\\$(basename "$f")|$args"; done
W98_MEDIA_TEST=$OUT W98_WAV=$OUT/out.wav "$BIN" --exe 'D:\t\t.exe' --args "$args" --headless --lenient -v \
    --saves "$OUT/saves" --shots "$OUT" --timeout 120 > "$OUT/log.txt" 2>&1 || { grep -E 'FAIL|FATAL|stub|missing' "$OUT/log.txt" | head -40; echo "log: $OUT/log.txt"; exit 1; }
grep -E 'movie|decoded|codec|selftest' "$OUT/log.txt"
echo "media tests passed ($OUT)"
