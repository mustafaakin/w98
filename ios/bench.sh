#!/bin/bash
# Plays the tests/play scripts on the iPad, muted and with throwaway saves, all in one app launch.
#   ios/bench.sh [game...|all]  results in ${OUT:-build/ios-bench}; all = every script in tests/play
# BATCH=n restarts the app after every n games.
# Games without a script are booted and measured after 15 s.
# W98_SIM=<udid> runs on a simulator instead. W98_ARGS adds runtime flags (e.g. "--scale 3").
set -e
cd "$(dirname "$0")/.."
. ios/env.sh; [ -n "$W98_SIM" ] || w98_need_device; DEV=$W98_DEVICE; APP=$W98_BUNDLE_ID
OUT=${OUT:-build/ios-bench}; mkdir -p "$OUT"
GAMES=${*:-nfs2 caesar3 tarzan wc98 fifa98}
[ "$GAMES" = all ] && GAMES=$(ls tests/play/*.txt | xargs -n1 basename | sed 's/\.txt$//' | tr '\n' ' ')
set -- $GAMES
if [ -n "$BATCH" ] && [ $# -gt "$BATCH" ]; then
    while [ $# -gt 0 ]; do
        n=$(( $# < BATCH ? $# : BATCH ))
        OUT=$OUT ios/bench.sh "${@:1:$n}" || true
        shift $n
    done
    exit 0
fi
DOM="--device $DEV --domain-type appDataContainer --domain-identifier $APP"

T=150; for g in $GAMES; do [ -f tests/play/$g.txt ] && { t=$(python3 tests/play/check.py timeout $g 1.5); [ $t -gt $T ] && T=$t; }; done
export T
ENV=$(python3 - $GAMES <<'PY'
import json, os, sys
g = sys.argv[1:]
def script(x):
    f = f"tests/play/{x}.txt"
    if not os.path.exists(f): return f"wait 15; fps; wait 5; fps; shot {x}; quit"  # no script: just boot
    return ";".join(l.strip() for l in open(f) if l.strip() and not l.startswith("#")) + ";quit"
sc = [script(x) for x in g]
print(json.dumps({"W98_GAME": ",".join(g), "W98_SCRIPT": "||".join(sc), "W98_MUTE": "1", "W98_FRESH": "1",
                  "W98_EXIT": "1", "W98_ARGS": f"--meter --timeout {os.environ['T']} " + os.environ.get("W98_ARGS", "")}))
PY
)
get() { python3 -c 'import json,sys; print(json.loads(sys.argv[1])[sys.argv[2]])' "$ENV" "$1"; }

if [ -n "$W98_SIM" ]; then
    for k in W98_GAME W98_SCRIPT W98_MUTE W98_FRESH W98_EXIT W98_ARGS; do export "SIMCTL_CHILD_$k=$(get $k)"; done
    xcrun simctl launch --terminate-running-process --console-pty "$W98_SIM" $APP > /dev/null
    D=$(xcrun simctl get_app_container "$W98_SIM" $APP data)/Documents
    for g in $GAMES; do cp "$D/logs/$g.log" "$OUT/" || true; cp "$D/logs/bench/$g.png" "$OUT/" 2>/dev/null || true; done
else
    for try in 1 2 3; do
        xcrun devicectl device process launch --device "$DEV" --terminate-existing --environment-variables "$ENV" \
            --json-output "$OUT/launch.json" $APP > "$OUT/launch.log" 2>&1 && break
        cat "$OUT/launch.log"; [ $try = 3 ] && exit 1; sleep 10
    done
    PID=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["result"]["process"]["processIdentifier"])' "$OUT/launch.json")
    trap 'xcrun devicectl device process terminate --device "$DEV" --pid "$PID" > /dev/null 2>&1 || true' EXIT
    n=$(echo $GAMES | wc -w); end=$((SECONDS + n * (T + 20)))
    while [ $SECONDS -lt $end ]; do
        sleep 10
        if xcrun devicectl device info processes --device "$DEV" --search "$PID" > "$OUT/ps.log" 2>/dev/null && ! grep -q "w98.app" "$OUT/ps.log"; then break; fi
    done
    for g in $GAMES; do
        rm -f "$OUT/$g.log" "$OUT/$g.png"
        xcrun devicectl device copy from $DOM --source "Documents/logs/$g.log" --destination "$OUT/$g.log" > /dev/null 2>&1 || true
        xcrun devicectl device copy from $DOM --source "Documents/logs/bench/$g.png" --destination "$OUT/$g.png" > /dev/null 2>&1 || true
    done
fi
for g in $GAMES; do
    L=$OUT/$g.log
    [ -f "$L" ] || { echo "FAIL $g: no log"; continue; }
    r=$(grep '] fps ' "$L" | tail -1 | sed 's/.*] //')
    [ "$(grep -c '] fps ' "$L")" -ge 2 ] && s=ok || s=FAIL
    echo "$s $g: $r $(grep -E 'FATAL|not installed' "$L" | head -1) [$(grep -o 'session [0-9]*.*pid [0-9]*' "$L")]"
done
# Judge the screenshots and sound like the Mac suite does.
J=""; for g in $GAMES; do [ -f tests/play/$g.txt ] && [ -f "$OUT/$g.log" ] && J="$J $g"; done
[ -z "$J" ] || CHECK=1 GAMES="$J" OUT="$OUT" tests/play/run.sh iPad || true
