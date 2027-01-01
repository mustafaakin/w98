#!/bin/bash
# Wraps the w98 binary in a Mac app bundle. Usage: tools/bundle.sh [binary] [output.app]
# The bundle holds the executable and the upscaler model; games and data stay in the project root, which is found by
# walking up from the executable or, if the app was moved, from the path recorded in Resources/root.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${1:-$ROOT/build/w98}
APP=${2:-$ROOT/build/w98.app}
[ -x "$BIN" ] || { echo "no binary at $BIN (run make first)" >&2; exit 1; }

T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
C=$T/w98.app/Contents
mkdir -p "$C/MacOS" "$C/Resources" "$T/w98.iconset"
cp "$BIN" "$C/MacOS/w98"
echo "$ROOT" > "$C/Resources/root"
[ ! -d "$ROOT/models" ] || cp -R "$ROOT/models" "$C/Resources/models"

# ---- icon
swift "$ROOT/tools/icon.swift" "$T/icon.png" mac
for n in 16 32 128 256 512; do
    sips -z $n $n "$T/icon.png" --out "$T/w98.iconset/icon_${n}x${n}.png" >/dev/null
    sips -z $((n * 2)) $((n * 2)) "$T/icon.png" --out "$T/w98.iconset/icon_${n}x${n}@2x.png" >/dev/null
done
iconutil -c icns "$T/w98.iconset" -o "$C/Resources/w98.icns"

cat > "$C/Info.plist" <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key><string>w98</string>
    <key>CFBundleDisplayName</key><string>w98</string>
    <key>CFBundleIdentifier</key><string>com.w98.mac</string>
    <key>CFBundleExecutable</key><string>w98</string>
    <key>CFBundleIconFile</key><string>w98</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
    <key>CFBundleShortVersionString</key><string>1.0</string>
    <key>CFBundleVersion</key><string>1</string>
    <key>LSMinimumSystemVersion</key><string>14.0</string>
    <key>LSApplicationCategoryType</key><string>public.app-category.games</string>
    <key>NSHighResolutionCapable</key><true/>
    <key>NSPrincipalClass</key><string>NSApplication</string>
    <key>NSSupportsAutomaticGraphicsSwitching</key><true/>
    <key>GCSupportsControllerUserInteraction</key><true/>
    <key>UTExportedTypeDeclarations</key>
    <array><dict>
        <key>UTTypeIdentifier</key><string>com.w98.package</string>
        <key>UTTypeDescription</key><string>w98 Game Package</string>
        <key>UTTypeConformsTo</key><array><string>public.data</string><string>public.content</string></array>
        <key>UTTypeIconFile</key><string>w98</string>
        <key>UTTypeTagSpecification</key><dict>
            <key>public.filename-extension</key><array><string>w98</string></array>
            <key>public.mime-type</key><array><string>application/x-w98</string></array>
        </dict>
    </dict></array>
    <key>CFBundleDocumentTypes</key>
    <array><dict>
        <key>CFBundleTypeName</key><string>w98 Game Package</string>
        <key>CFBundleTypeRole</key><string>Viewer</string>
        <key>LSHandlerRank</key><string>Owner</string>
        <key>CFBundleTypeIconFile</key><string>w98</string>
        <key>LSItemContentTypes</key><array><string>com.w98.package</string></array>
    </dict></array>
</dict>
</plist>
EOF
printf 'APPL????' > "$C/PkgInfo"
codesign --force --sign - "$T/w98.app" 2>/dev/null
mkdir -p "$(dirname "$APP")"
rm -rf "$APP"
mv "$T/w98.app" "$APP"
touch "$APP"
echo "bundled $APP"
