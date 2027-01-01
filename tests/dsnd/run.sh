#!/bin/sh
# Standalone tests for src/dos/dsnd*. Usage: tests/dsnd/run.sh
set -e
cd "$(dirname "$0")/../.."
unset W98_DSND W98_DSND_SOLO W98_OPL W98_WAV
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -fno-strict-aliasing -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Isrc -Wall -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter -Wno-missing-field-initializers \
    src/audio/mixer.cpp src/audio/synth.cpp src/dos/dsnd*.cpp tests/dsnd/test.cpp -o "$OUT/dsnd_test"
"$OUT/dsnd_test" tap
"$OUT/dsnd_test" off
"$OUT/dsnd_test" mixer
echo "dsnd tests passed"
