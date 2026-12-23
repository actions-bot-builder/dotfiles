#!/usr/bin/env bash
# Capture MyMedia's 100%-CPU thread.
#
# Runs the real mymedia binary under gdb (the window behaves normally) and
# watches every thread. As soon as one thread burns ~1.5 s of CPU in 3 s while
# the app is idle, gdb is interrupted and every thread's backtrace is written
# to ~/mymedia-spin.txt.
#
#   chmod +x mymedia-spin-capture.sh
#   ./mymedia-spin-capture.sh          # then use MyMedia as usual
#
# Ctrl+C ends the capture. Send me ~/mymedia-spin.txt.
set -u

BIN=${BIN:-$HOME/.local/bin/mymedia}
OUT=${OUT:-$HOME/mymedia-spin.txt}
: > "$OUT"

gdb -q -batch \
    -iex 'set debuginfod enabled on' \
    -ex 'set pagination off' \
    -ex 'set confirm off' \
    -ex run \
    -ex 'echo \n==== THREAD STACKS ====\n' \
    -ex 'info threads' \
    -ex 'thread apply all bt 40' \
    -ex kill \
    --args "$BIN" --tab=watchlist >"$OUT" 2>&1 &
GDB=$!
trap 'kill $GDB 2>/dev/null; wait $GDB 2>/dev/null; exit 130' INT TERM

INF=""
for _ in $(seq 1 60); do
    INF=$(pgrep -P "$GDB" -x mymedia | head -1)
    [ -n "$INF" ] && break
    sleep 0.5
done
if [ -z "$INF" ]; then
    echo "mymedia never started; see $OUT"
    wait "$GDB"
    exit 1
fi
echo "watching pid $INF, log: $OUT"

sample() {
    for t in /proc/$1/task/*; do
        c=$(cat "$t/comm" 2>/dev/null) || continue
        a=$(awk '{print $14+$15}' "$t/stat" 2>/dev/null) || continue
        printf '%s=%s\n' "$c" "$a"
    done
}

while kill -0 "$INF" 2>/dev/null; do
    sleep 3
    sample "$INF" | sort > /tmp/mm-watch-a.txt
    sleep 3
    sample "$INF" | sort > /tmp/mm-watch-b.txt
    hot=$(join /tmp/mm-watch-a.txt /tmp/mm-watch-b.txt |
          awk '{d=$3-$2; if (d>=150) print $1" (+"d" ticks in 3s)"}')
    if [ -n "$hot" ]; then
        echo "spinning thread found: $hot -- capturing stacks"
        kill -INT "$GDB" 2>/dev/null
        wait "$GDB" 2>/dev/null
        echo "stacks written to $OUT"
        exit 0
    fi
done

echo "mymedia exited before any thread spun; see $OUT"
wait "$GDB" 2>/dev/null
