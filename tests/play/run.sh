#!/bin/bash
# Plays games headless into gameplay and checks the result. Usage: tests/play/run.sh [extra w98 flags]
#   GAMES="a b"   games to run (default: every script here), always in catalog order
#   JOBS=4        games running at once
#   BIN=build/w98 OUT=build/play
#   TIMEOUT=s     override the per-game timeout
#   REF=1         record the screenshots of this run as references (REF=add keeps the old ones)
#   CHECK=1       only re-judge an existing OUT directory (e.g. from ios/bench.sh)
# Games that are not installed are skipped.
# Writes OUT/summary.md and OUT/sheet.jpg. Exits nonzero if any game failed.
cd "$(dirname "$0")/../.."
OUT=${OUT:-build/play}; BIN=${BIN:-build/w98}; JOBS=${JOBS:-4}; C=tests/play/check.py

want=${GAMES:-$(for f in tests/play/*.txt; do basename "$f" .txt; done)}
[ -n "$CHECK" ] && [ -z "$GAMES" ] && want=$(for f in "$OUT"/*.log; do g=$(basename "$f" .log); [ -f tests/play/$g.txt ] && echo $g; done)
order=$(for g in $want; do n=$(sed -n 's/^num=//p' games/$g.ini 2>/dev/null); echo "${n:-999} $g"; done | sort -n -k1,1 -k2,2 | awk '{print $2}')

if [ -n "$CHECK" ]; then
    echo $order > "$OUT/order"
    for g in $order; do python3 $C run "$OUT" $g; done
    python3 $C summary "$OUT" "$@"; exit
fi

[ -x "$BIN" ] || { echo "no binary $BIN"; exit 1; }
# Skip games that are not installed, unless the caller points at other data.
case " $* " in *" --data "*|*" --iso "*|*" --discs "*|*" --games "*) ;; *)
    have=$(python3 -B tests/play/avail.py $order) || exit 1
    for g in $order; do grep -qx "$g" <<<"$have" || missing="$missing $g"; done
    [ -n "$have" ] || { echo "play tests skipped: no installed games found in data/ and the disc folder"; exit 0; }
    [ -z "$missing" ] || echo "skipped (not installed):$missing"
    order=$have ;;
esac
rm -rf "$OUT"; mkdir -p "$OUT"
echo $order > "$OUT/order"
scale=1; case " $* " in *" --nojit "*) scale=1.5;; esac

one() {
    g=$1; shift
    t=${TIMEOUT:-$(python3 $C timeout $g $scale)}
    { grep -v '^#' tests/play/$g.txt; echo; echo quit; } > "$OUT/$g.txt"
    W98_MUTE=1 nice -n 15 "$BIN" $g --headless --meter --saves "$OUT/saves-$g" --shots "$OUT" --timeout $t \
        --script "@$OUT/$g.txt" "$@" > "$OUT/$g.log" 2>&1 < /dev/null &
    pid=$!
    trap "kill $pid 2>/dev/null; exit 130" TERM
    # A hung runtime never reaches its own timeout.
    end=$((SECONDS + t + 30))
    while kill -0 $pid 2>/dev/null; do
        [ $SECONDS -gt $end ] && { echo "FATAL: hung, killed" >> "$OUT/$g.log"; kill -9 $pid; break; }
        sleep 0.5
    done
    wait $pid; r=$?
    trap - TERM
    if [ -n "$REF" ] && [ $r = 0 ] && [ -s "$OUT/$g.png" ]; then
        [ "$REF" = add ] && m=add || m=ref; python3 $C $m $g "$OUT/$g.png"
    fi
    python3 $C run "$OUT" $g $r
    rm -rf "$OUT/saves-$g"
}

trap 'kill $(jobs -p) 2>/dev/null; exit 130' INT TERM
for g in $order; do
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do sleep 0.5; done
    one $g "$@" &
done
wait
python3 $C summary "$OUT" "$*"
