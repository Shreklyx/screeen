#!/usr/bin/env bash
# A pause and sending everyone out are two things, end to end (the server, a native sharer, native viewers – ss-cli)
# in a permanent room: a pause leaves the viewers in, they see it go on; sent out, they see no more of it by
# themselves – not even one whose line was broken just then –, and come in again only when they open the room.
# Usage: [SCREEEN_SERVER_BINARY=…] native/tests/sharing_session.sh BUILD_DIR [HTTP_PORT] [UDP_PORT]
set -u
B=${1:-build}
PORT=${2:-8142}
UDP=${3:-3542}
LINE=$((PORT + 1))
cli="$B/ss-cli"
srv="http://127.0.0.1:$PORT"
h265=native/tests/data/test.h265
dir=$(mktemp -d); [ -n "${KEEP:-}" ] && echo "logs: $dir"
fail=0
ok() { echo "ok - $1"; }
bad() { echo "not ok - $1"; fail=1; }
check() { node -e "const r=JSON.parse(require('fs').readFileSync('$1','utf8').split('\n').find(l=>l.startsWith('RESULT ')).slice(7)); process.exit(($2)?0:1)" 2>/dev/null; }
result() { grep '^RESULT' "$1" | cut -c1-300; }
said() { for i in $(seq 1 150); do grep -q "^$2" "$1" 2>/dev/null && return 0; sleep 0.1; done; return 1; }
event() { local f=$1 p lines; shift; lines=$(grep '^EVENT' "$f"); for p in "$@"; do lines=$(printf '%s\n' "$lines" | grep -F -- "$p"); done; [ -n "$lines" ]; }
events() { grep '^EVENT' "$1" | grep -v stats | cut -c1-200 | tail -4; }

if [ -n "${SCREEEN_SERVER_BINARY:-}" ]; then
  HOST=127.0.0.1 PORT=$PORT HOST_PASSWORD=ci DIRECT_PORT=$UDP DATA_DIR="$dir/data" "$SCREEEN_SERVER_BINARY" > "$dir/server.log" 2>&1 &
else
  PORT=$PORT HOST_PASSWORD=ci DIRECT_PORT=$UDP DATA_DIR="$dir/data" node server/server.js > "$dir/server.log" 2>&1 &
fi
server=$!
node native/tests/line.mjs $LINE $PORT "$dir/broken" &
line=$!
trap 'kill $server $line 2>/dev/null; [ -n "${KEEP:-}" ] || rm -rf "$dir"' EXIT
sleep 1.5

# 1. a pause of three seconds; the viewer stays in, and the picture goes on for it
"$cli" host --server $srv --password ci --hevc $h265 --permanent --seconds 13 --pause-at 4 --live-at 7 > "$dir/p-host.log" &
h=$!; said "$dir/p-host.log" ROOM; room=$(grep '^ROOM' "$dir/p-host.log" | awk '{print $2}')
"$cli" view --server $srv --code "$room" --seconds 11 --hevc > "$dir/p-view.log"
wait $h
check "$dir/p-view.log" "r.hevcFrames>150 && r.maxGap>2000 && r.lastGap<1000" && ! event "$dir/p-view.log" '"type":"closed"' \
  && ok "paused: the viewer stays in, and sees it go on" || bad "pause: $(result "$dir/p-view.log") $(events "$dir/p-view.log")"

# 2. sent out while watching – and one whose line is broken just then; the room's sharer goes on
"$cli" host --server $srv --password ci --hevc $h265 --permanent --seconds 22 --dismiss-at 6 > "$dir/d-host.log" &
h=$!; said "$dir/d-host.log" ROOM; room=$(grep '^ROOM' "$dir/d-host.log" | awk '{print $2}')
"$cli" view --server $srv --code "$room" --seconds 18 --hevc > "$dir/d-in.log" & a=$!
"$cli" view --server "http://127.0.0.1:$LINE" --code "$room" --seconds 18 --hevc > "$dir/d-broken.log" & b=$!
sleep 4.5; touch "$dir/broken"
said "$dir/d-host.log" DISMISS; sleep 1.5; rm "$dir/broken"
sleep 2
"$cli" view --server $srv --code "$room" --seconds 4 --hevc > "$dir/d-again.log"
wait $a $b $h
event "$dir/d-host.log" '"type":"dismissed"' '"ok":true' && ok "the sharer is told that everyone was sent out" || bad "dismissed: $(events "$dir/d-host.log")"
check "$dir/d-in.log" "r.hevcFrames>30 && r.lastGap>8000" && event "$dir/d-in.log" '"type":"closed"' '"reason":"dismissed"' \
  && ok "sent out: the viewer sees no more of it by itself" || bad "sent out: $(result "$dir/d-in.log") $(events "$dir/d-in.log")"
check "$dir/d-broken.log" "r.hevcFrames>30 && r.lastGap>8000" && event "$dir/d-broken.log" '"type":"closed"' '"reason":"dismissed"' \
  && ok "nor does one whose line was broken just then" || bad "broken line: $(result "$dir/d-broken.log") $(events "$dir/d-broken.log")"
check "$dir/d-again.log" "r.hevcFrames>30" && ok "the room opened again: the picture is there" || bad "again: $(result "$dir/d-again.log") $(events "$dir/d-again.log")"

[ $fail = 0 ] && echo "sharing sessions: all passed" || echo "sharing sessions: FAILED"
exit $fail
