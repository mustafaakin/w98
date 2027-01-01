#!/bin/sh
# Standalone tests for src/audio. Usage: tests/audio/run.sh
set -e
cd "$(dirname "$0")/../.."
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Isrc -Wall -Wno-unused-function -Wno-unused-parameter -Wno-missing-field-initializers \
    src/audio/*.cpp tests/audio/test.cpp -o "$OUT/audio_test"
W98_WAV="$OUT/out.wav" "$OUT/audio_test" headless
[ ! -f data/C/WINDOWS/SYSTEM/GM.DLS ] || W98_WAV="$OUT/dls.wav" "$OUT/audio_test" headless data/C/WINDOWS/SYSTEM/GM.DLS
"$OUT/audio_test" threaded
echo "audio tests passed"
