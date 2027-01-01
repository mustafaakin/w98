# Sourced by the iOS scripts. Resolves signing and device settings from the environment, then
# <root>/w98.local, then sensible defaults:
#   W98_TEAM       Apple developer team id (default: the team of your Apple Development certificate)
#   W98_BUNDLE_ID  app bundle id (default: dev.w98.t<team>.app, or dev.w98.app without a team)
#   W98_DEVICE     UDID of the iPad or iPhone (default: the first connected iPad, else iPhone)
#   W98_ENTITLEMENTS  0 builds without the memory entitlements (ios/build.sh also falls back on its own)
#   W98_DISCS      disc folder (default: <root>/discs)
W98_ENV_ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)

w98_conf() {
    local v; eval "v=\${$1:-}"
    if [ -z "$v" ] && [ -f "$W98_ENV_ROOT/w98.local" ]; then
        v=$(sed -n "s/^$1=//p" "$W98_ENV_ROOT/w98.local" | tail -1 | tr -d '\r' | sed "s/ *\$//; s/^[\"']\(.*\)[\"']\$/\1/")
    fi
    echo "$v"
}

w98_find_team() {
    security find-certificate -c "Apple Development" -p 2>/dev/null |
        openssl x509 -noout -subject -nameopt multiline 2>/dev/null |
        awk -F'= ' '/organizationalUnitName/ { print $2; exit }'
}

w98_find_device() {
    local l d
    l=$(xcrun devicectl list devices 2>/dev/null | grep -v simulated | grep -E 'available|connected' | grep -v unavailable)
    for d in iPad iPhone; do
        d=$(echo "$l" | grep "$d" | grep -oE '[0-9A-Fa-f]{8}-[0-9A-Fa-f-]{16,}|[0-9a-f]{40}' | head -1)
        [ -n "$d" ] && { echo "$d"; return; }
    done
}

W98_TEAM=$(w98_conf W98_TEAM)
[ -n "$W98_TEAM" ] || W98_TEAM=$(w98_find_team)
W98_BUNDLE_ID=$(w98_conf W98_BUNDLE_ID)
if [ -z "$W98_BUNDLE_ID" ]; then
    if [ -n "$W98_TEAM" ]; then W98_BUNDLE_ID="dev.w98.t$(echo "$W98_TEAM" | tr 'A-Z' 'a-z').app"
    else W98_BUNDLE_ID=dev.w98.app; fi
fi
W98_DEVICE=$(w98_conf W98_DEVICE)
export W98_TEAM W98_BUNDLE_ID W98_DEVICE

w98_need_device() {
    [ -n "$W98_DEVICE" ] || W98_DEVICE=$(w98_find_device)
    if [ -z "$W98_DEVICE" ]; then
        echo "No iPad or iPhone found. Connect one, or set W98_DEVICE=<udid> (see 'xcrun devicectl list devices')." >&2
        exit 1
    fi
    export W98_DEVICE
}
