#!/bin/sh
# Builds and runs the segmented CPU tests. Usage: tests/cpu16/run.sh [fuzz cases]
set -e
cd "$(dirname "$0")/../.."
OUT=tests/cpu16/out
mkdir -p "$OUT/o"
CXX=${CXX:-clang++}
FLAGS="-std=c++20 -O2 -fno-strict-aliasing -Isrc -Wall -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers -Wno-unused-parameter"
pids=""; objs=""
for f in src/cpu/*.cpp src/win16/cpu16*.cpp; do
    o="$OUT/o/$(basename "$f" .cpp).o"
    $CXX $FLAGS -c "$f" -o "$o" &
    pids="$pids $!"; objs="$objs $o"
done
for t in unit fuzz bench; do $CXX $FLAGS -c "tests/cpu16/$t.cpp" -o "$OUT/$t.o" & pids="$pids $!"; done
CAP=""; CAPLIB=""
for d in /opt/homebrew /usr/local; do
    if [ -z "$CAP" ] && [ -f "$d/include/capstone/capstone.h" ] && [ -f "$d/lib/libcapstone.a" ]; then
        CAP="-DHAVE_CAPSTONE -I$d/include"; CAPLIB="$d/lib/libcapstone.a"
    fi
done
$CXX $FLAGS $CAP -c tests/cpu16/coverage.cpp -o "$OUT/coverage.o" &
pids="$pids $!"
for p in $pids; do wait "$p"; done
for t in unit fuzz bench; do $CXX $objs "$OUT/$t.o" -o "$OUT/$t"; done
$CXX $objs "$OUT/coverage.o" $CAPLIB -o "$OUT/coverage"

[ -n "$CAP" ] || echo "coverage: capstone not found, length cross-check skipped"
"$OUT/unit"
"$OUT/fuzz" "${1:-20000}"
set --
for f in data/D/TIMON/jungle.exe data/D/TIMON/uninstal.exe data/D/TIMON/junga01.dll data/D/TIMON/jungr01.dll \
    data/D/TIMON/jungs01.dll data/D/TIMON/jungu01.dll data/D/CSHADOW/COLDSHDW/MSS16.DLL data/D/CSHADOW/COLDSHDW/PMPRO62.DLL \
    data/D/CSHADOW/COLDSHDW/WDIR62.DLL data/D/ReVolt/mss16.dll; do
    if [ -f "$f" ]; then set -- "$@" "$f"; fi
done
if [ $# -gt 0 ]; then "$OUT/coverage" "$@"; else echo "coverage: no game data, skipped"; fi
"$OUT/bench" 30
echo "cpu16 tests passed"
