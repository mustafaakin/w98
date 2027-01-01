#!/bin/bash
# Build the iOS app.
#   ios/build.sh [sim|device] [--no-install]
# device (default) also installs on a connected iPad or iPhone. W98_TEAM, W98_BUNDLE_ID and W98_DEVICE set signing and the target
# (see ios/env.sh). The runtime is reset between
# sessions; W98_SLOTS sets how many spare copies exist in case one gets stuck. If src/ does not build after W98_TRIES
# attempts, the last good snapshot is used. W98_SRC=<dir> builds from another copy of src.
set -e
cd "$(dirname "$0")"
IOS=$PWD; ROOT=$(cd .. && pwd)
. ./env.sh
SLOTS=${W98_SLOTS:-3}
MODE=${1:-device}
command -v xcodegen > /dev/null || { echo "xcodegen is required: brew install xcodegen"; exit 1; }
if [ "$MODE" != sim ]; then
    [ -n "$W98_TEAM" ] || { echo "No Apple developer team found. Sign in under Xcode > Settings > Accounts, or put W98_TEAM=<team id> in w98.local. 'ios/build.sh sim' needs no team."; exit 1; }
    [ "$2" = --no-install ] || w98_need_device
fi
DEV=$W98_DEVICE
if [ "$MODE" = sim ]; then SDK=iphonesimulator; T=arm64-apple-ios18.0-simulator; DEST='generic/platform=iOS Simulator'
else SDK=iphoneos; T=arm64-apple-ios18.0; DEST='generic/platform=iOS'; [ "$2" != --no-install ] && DEST="id=$DEV"; fi

RT=$ROOT/build/ios-rt; OUT=$RT/$SDK; SNAP=$ROOT/build/dev/ios-src; GOOD=$ROOT/build/dev/ios-src-good
mkdir -p "$OUT" "$SNAP"

# ---- runtime, built from a snapshot so concurrent edits to src/ can't tear the build ----
build_rt() { make -f "$IOS/Runtime/Makefile" -j"$(sysctl -n hw.ncpu)" S="$SNAP" O="$OUT" R="$IOS/Runtime" T=$T SDK=$SDK > "$OUT/build.log" 2>&1; }
ok=0
TRIES=${W98_TRIES:-3}
for try in $(seq 1 $TRIES); do
    rsync -rlp --checksum --delete "${W98_SRC:-$ROOT/src}/" "$SNAP/"
    if build_rt; then ok=1; rsync -rlp --checksum --delete "$SNAP/" "$GOOD/"; break; fi
    echo "runtime build failed (try $try):"; grep -E 'error|Undefined|"' "$OUT/build.log" | head -8
    [ $try = $TRIES ] || sleep 20
done
if [ $ok = 0 ]; then
    [ -d "$GOOD" ] || { echo "no working snapshot of src/"; exit 1; }
    echo "falling back to the last good snapshot in $GOOD"
    rsync -rlp --checksum --delete "$GOOD/" "$SNAP/"
    build_rt || { grep -E 'error|Undefined|"' "$OUT/build.log" | head -20; exit 1; }
fi

# ---- one framework per session slot ----
FW=$OUT/Frameworks
if [ ! "$FW/.stamp$SLOTS-$W98_BUNDLE_ID" -nt "$OUT/w98rt.dylib" ]; then
    rm -rf "$FW"; mkdir -p "$FW"
    for i in $(seq 0 $((SLOTS - 1))); do
        n=w98rt$i; d=$FW/$n.framework; mkdir -p "$d"
        cp "$OUT/w98rt.dylib" "$d/$n"
        install_name_tool -id "@rpath/$n.framework/$n" "$d/$n" 2>/dev/null
        cat > "$d/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>$n</string>
<key>CFBundleIdentifier</key><string>$W98_BUNDLE_ID.$n</string>
<key>CFBundleName</key><string>$n</string>
<key>CFBundlePackageType</key><string>FMWK</string>
<key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
<key>CFBundleShortVersionString</key><string>1.0</string>
<key>CFBundleVersion</key><string>1</string>
<key>CFBundleSupportedPlatforms</key><array><string>$([ $SDK = iphoneos ] && echo iPhoneOS || echo iPhoneSimulator)</string></array>
<key>MinimumOSVersion</key><string>18.0</string>
</dict></plist>
EOF
    done
    touch "$FW/.stamp$SLOTS-$W98_BUNDLE_ID"
fi

# ---- bundled catalog and art ----
RES=$RT/res
mkdir -p "$RES/games" "$RES/art/covers" "$RES/art/shots"
python3 -B "$ROOT/tools/paths.py" export "$RES/games"   # games/ merged with data/local/
art() {  # art <subdir> <max pixels>
    for f in "$ROOT/data/art/$1/"*.jpg; do
        [ -f "$f" ] || continue
        o=$RES/art/$1/$(basename "$f")
        [ "$o" -nt "$f" ] && continue
        m=$(sips -g pixelWidth -g pixelHeight "$f" | awk '/pixel/ && $2 > m { m = $2 } END { print m + 0 }')
        if [ "$m" -gt "$2" ]; then sips -Z "$2" -s format jpeg -s formatOptions 82 "$f" --out "$o" > /dev/null
        else cp "$f" "$o"; touch "$o"; fi
    done
}
art covers 600; art shots 960
mkdir -p "$RES/models"; [ ! -d "$ROOT/models" ] || rsync -a --delete "$ROOT/models/" "$RES/models/"

[ -f Assets.xcassets/AppIcon.appiconset/icon.png ] || swift "$ROOT/tools/icon.swift" Assets.xcassets/AppIcon.appiconset/icon.png

xcodegen generate -q
LOG=$ROOT/build/ios.log
xb() { xcodebuild -project w98.xcodeproj -scheme w98 -configuration Release -destination "$DEST" -derivedDataPath "$ROOT/build/ios" \
    -allowProvisioningUpdates -allowProvisioningDeviceRegistration ARCHS=arm64 ONLY_ACTIVE_ARCH=NO "$@" build > "$LOG" 2>&1; }
note="Building without the extended memory entitlements. Most games run fine; very demanding ones may run out of memory."
if [ "$(w98_conf W98_ENTITLEMENTS)" = 0 ]; then echo "$note"; ENT=CODE_SIGN_ENTITLEMENTS=; else ENT=; fi
if ! xb $ENT; then
    # Free Apple accounts cannot sign the memory entitlements.
    if [ "$MODE" != sim ] && [ -z "$ENT" ] && grep -qiE 'entitlement|extended-virtual-addressing|increased-memory|Extended Virtual Addressing|Increased Memory|Personal development teams|provisioning profile' "$LOG"; then
        cp "$LOG" "$LOG.entitlements"
        echo "Signing with the memory entitlements failed (details in $LOG.entitlements)."
        echo "$note"
        xb CODE_SIGN_ENTITLEMENTS= || { grep -E 'error:' "$LOG" | sort -u | cut -c1-300 | head -20; exit 1; }
    else
        grep -v '^ *|' | grep -E 'ld: |error:|Undefined|referenced from|^  "' "$LOG" | sort -u | cut -c1-300 | head -40; exit 1
    fi
fi
APP=$ROOT/build/ios/Build/Products/Release-$SDK/w98.app
echo "built $APP"
if [ "$MODE" != sim ] && [ "$2" != --no-install ]; then
    xcrun devicectl device install app --device "$DEV" "$APP"
fi
