#!/bin/bash
# Plays packaged games with the local install, catalog and disc images made unreachable.
#   GAMES="nfs2 caesar3" BIN=build/w98 PKG=build/packages OUT=build/packplay tests/pack/play.sh [extra w98 flags]
cd "$(dirname "$0")/../.."
ls "${PKG:-build/packages}"/*.w98 >/dev/null 2>&1 || { echo "pack play tests skipped: no packages in ${PKG:-build/packages}"; exit 0; }
R=$(pwd -P); PKG=$(cd "${PKG:-build/packages}" && pwd -P); BIN=$(cd "$(dirname "${BIN:-build/w98}")" && pwd -P)/$(basename "${BIN:-build/w98}")
OUT=${OUT:-build/packplay}; rm -rf "$OUT"; mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd -P)
DISCS=$(cd "$(python3 -B -c 'import sys; sys.path.insert(0, "tools"); import paths; print(paths.discs())')" 2>/dev/null && pwd -P)
SB="(version 1)(allow default)(deny file-read* file-write* (subpath \"$R/data\") (subpath \"$R/games\") (subpath \"$R/saves\") (subpath \"${DISCS:-/nonexistent}\")"
# Follow symlinked data folders too.
for l in "$R"/data/* "$R"/data/*/*; do [ -L "$l" ] && SB="$SB (subpath \"$(cd "$l" 2>/dev/null && pwd -P || echo /nonexistent)\")"; done
SB="$SB)"
for g in ${GAMES:-nfs2 tarzan caesar3 airfix}; do
  [ -f "$PKG/$g.w98" ] || { echo "skip $g: no package"; continue; }
  (
    { grep -v '^#' tests/play/$g.txt; echo quit; } > "$OUT/$g.txt"
    mkdir -p "$OUT/home-$g"
    (cd "$OUT" && HOME="$OUT/home-$g" W98_ROOT="$OUT/home-$g" W98_MUTE=1 sandbox-exec -p "$SB" nice -n 10 "$BIN" "$PKG/$g.w98" --headless \
        --shots "$OUT" --timeout 200 --script "@$OUT/$g.txt" "$@" > "$OUT/$g.log" 2>&1)
    r=$?
    [ $r = 0 ] && [ -s "$OUT/$g.png" ] && [ -d "$OUT/home-$g/Library/Application Support/w98/saves/$g" ] && s=ok || s=FAIL
    echo "$s $g: $(grep -o "disc '.*' mounted.*" "$OUT/$g.log") $(grep fps "$OUT/$g.log" | tail -1 | sed 's/.*] //') $(grep FATAL "$OUT/$g.log")"
  ) &
  while [ "$(jobs -r | wc -l)" -ge "${JOBS:-3}" ]; do sleep 1; done
done
wait
! grep -l FATAL "$OUT"/*.log 2>/dev/null
