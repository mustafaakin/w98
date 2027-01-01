#!/bin/sh
# Exits nonzero when this machine has no Metal device (some virtual machines).
[ -z "$W98_NO_METAL" ] || exit 1
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
echo '#import <Metal/Metal.h>
int main() { return MTLCreateSystemDefaultDevice() ? 0 : 1; }' > "$T/m.m"
clang -fobjc-arc -framework Foundation -framework Metal "$T/m.m" -o "$T/m" || exit 1
"$T/m"
