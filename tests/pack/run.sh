#!/bin/sh
# Tests for the .w98 reader and the VFS over it. Usage: tests/pack/run.sh
set -e
cd "$(dirname "$0")/../.."
command -v python3 >/dev/null 2>&1 || { echo "pack tests skipped: python3 not found"; exit 0; }
OUT=$(mktemp -d /tmp/w98-pack-test.XXXX); trap 'rm -rf "$OUT"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Isrc \
    src/vfs.cpp src/games.cpp src/pack/*.cpp tests/pack/test.cpp -lz -o "$OUT/test"
python3 tests/pack/make.py "$OUT"
for c in basic cue big z64 far bad cut noini dos; do
    "$OUT/test" "$OUT" $c || { echo "pack test $c failed"; exit 1; }
done
# Dependency tracing writes one line per access.
rm -rf "$OUT/saves-basic"
W98_DEPS="$OUT/deps.tsv" "$OUT/test" "$OUT" basic
grep -q "file	load	D:.GAME.SMALL.TXT" "$OUT/deps.tsv"
# A DOS package runs its batch file, reads the disc and writes to the save overlay.
if [ -x "${BIN:-}" ] && ! tests/metal.sh; then echo "dos package run skipped: no Metal device"
elif [ -x "${BIN:-}" ]; then
    W98_MUTE=1 "$BIN" "$OUT/dos.w98" --headless --saves "$OUT/saves-dosrun" --shots "$OUT" --timeout 30 > "$OUT/dos.log" 2>&1 || { cat "$OUT/dos.log"; exit 1; }
    grep -q "from the disc" "$OUT/saves-dosrun/dos/OUT.TXT"
    grep -q "OLD.TXT" "$OUT/saves-dosrun/dos/.whiteout"
fi
echo "pack tests passed"
