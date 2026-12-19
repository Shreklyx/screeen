#!/usr/bin/env bash
# Input latency, measured (the Node server, a native sharer and a paired viewer – ss-cli, on one machine):
#   the paired device holds control and sends a key, 2000 mouse moves at 1000 Hz (each its own packet), a click and
#   a wheel notch, while the sharer streams a picture. The sharer reports, for every event it applied:
#     proc  – this computer's own part: from the packet read off the socket (before decryption) until the event was
#             pressed here (one clock, exact);
#     e2e   – the whole way, from the viewer's send to pressed here (the two clocks: on one machine nearly the same,
#             so close to exact here; between two computers it is an estimate).
#   Under three loads: a tiny lossless picture, 1280×720 colour bars at 60 fps, and 8K PQ tiles (a still picture:
#   after the first frame only its tile machinery runs, so it is no heavy stream).
#   Nothing is faked: the numbers come from the sharer's own report. It fails only if an event is lost or nothing
#   was measured; the numbers themselves are printed (BENCH lines), not judged.
# Usage: native/tests/input_bench.sh BUILD_DIR [HTTP_PORT] [UDP_PORT] [MOVES]
set -u
B=${1:-build}
PORT=${2:-8130}
UDP=${3:-3530}
MOVES=${4:-2000}
cli="$B/ss-cli"
srv="http://127.0.0.1:$PORT"
dir=$(mktemp -d); [ -n "${KEEP:-}" ] && echo "logs: $dir"
fail=0
ok() { echo "ok - $1"; }
bad() { echo "not ok - $1"; fail=1; }
code_of() { for i in $(seq 1 100); do grep -q '^CODE' "$1" 2>/dev/null && break; sleep 0.1; done; grep '^CODE' "$1" | awk '{print $2}'; }
room_of() { grep '^ROOM' "$1" | awk '{print $2}'; }

if [ -n "${SCREEEN_SERVER_BINARY:-}" ]; then
  HOST=127.0.0.1 PORT=$PORT HOST_PASSWORD=ci DIRECT_PORT=$UDP "$SCREEEN_SERVER_BINARY" > "$dir/server.log" 2>&1 &
else
  PORT=$PORT HOST_PASSWORD=ci DIRECT_PORT=$UDP node server/server.js > "$dir/server.log" 2>&1 &
fi
server=$!
trap 'kill $server 2>/dev/null; [ -n "${KEEP:-}" ] || rm -rf "$dir"' EXIT
sleep 1.5

hostKey="$dir/host.key"; phoneKey="$dir/viewer.key"; trust="$dir/trusted.txt"; : > "$trust"
secs=$(( MOVES / 1000 + 10 ))

run() { # NAME, the viewer's picture flags, the sharer's picture flags
  local name=$1 viewFlags=$2; shift 2
  "$cli" host --server $srv --password ci "$@" --seconds $((secs + 8)) --kind remote --device-key "$hostKey" --device-name "Bench PC" \
    --trust-file "$trust" --allow-pairing 20 --approve-pairing --log-viewers > "$dir/$name-host.log" 2>&1 &
  local h=$!
  local c; c=$(code_of "$dir/$name-host.log"); local room; room=$(room_of "$dir/$name-host.log")
  if [ ! -s "$trust" ]; then
    "$cli" view --server $srv --code "$room" --seconds 6 --kind remote --device-key "$phoneKey" --device-name "Bench viewer" \
      --trust-file "$dir/phone-trusted.txt" --pair > "$dir/pair.log" 2>&1
  fi
  # (the sharer's key comes from the pairing's file, as in the apps: on a command line Git Bash on Windows takes one
  # that begins with "/" – one in 64 – for a path, and changes it)
  "$cli" view --server $srv --code "$c" --seconds $secs --kind remote --device-key "$phoneKey" --trust-file "$dir/phone-trusted.txt" \
    --control "$MOVES" $viewFlags > "$dir/$name-view.log" 2>&1
  wait $h 2>/dev/null
  node - "$name" "$dir/$name-host.log" "$dir/$name-view.log" "$MOVES" <<'EOF'
const fs = require('fs');
const [name, hostLog, viewLog, moves] = process.argv.slice(2);
const lines = fs.readFileSync(hostLog, 'utf8').split('\n');
const ev = lines.filter((l) => l.startsWith('EVENT ')).map((l) => { try { return JSON.parse(l.slice(6)); } catch { return {}; } });
const off = ev.filter((e) => e.type === 'control' && e.on === false).pop();
const viewers = ev.filter((e) => e.type === 'viewers').map((e) => (e.list || e.viewers || []).find((v) => v.control)).filter((v) => v && v.inputMs).pop();
const input = lines.filter((l) => l.startsWith('INPUT ')).map((l) => JSON.parse(l.slice(6))).pop() || {};
const res = fs.readFileSync(viewLog, 'utf8').split('\n').filter((l) => l.startsWith('RESULT ')).map((l) => JSON.parse(l.slice(7))).pop() || {};
const want = Number(moves) + 5; // W down, the moves, click down/up, a wheel notch, W up
const st = (viewers && viewers.inputStats) || {};
const out = { load: name, sent: res.inputSent, applied: input.events, dx: input.dx, recovered: st.recovered, lost: st.lost,
  proc_us: off && off.inputProcUs, e2e_ms: viewers && viewers.inputMs, frames: (res.frames || 0) + (res.hevcFrames || 0) };
console.log('BENCH ' + JSON.stringify(out));
const okApplied = res.inputSent >= want && input.events >= want && input.dx === Number(moves) && !input.keysHeld;
console.log((okApplied ? 'ok - ' : 'not ok - ') + `${name}: every event applied (${input.events}/${res.inputSent})`);
console.log((off && off.inputProcUs && off.inputProcUs.n > 0 ? 'ok - ' : 'not ok - ') + `${name}: this computer's part measured`);
EOF
}

for load in "small|--pattern|" "bars|--pattern --bars|" "8k|--8k-pq|--8k-pq"; do
  IFS='|' read -r name hostFlags viewFlags <<< "$load"
  # shellcheck disable=SC2086
  run "$name" "$viewFlags" $hostFlags --fps 60 | tee "$dir/out.txt"
  grep -q '^not ok' "$dir/out.txt" || continue
  if [ $fail = 0 ]; then # why: what each side said (the first time only)
    for log in server pair "$name-host" "$name-view"; do
      echo "--- $log"
      grep -v '"type":"\(viewers\|view-stats\)"' "$dir/$log.log" 2>/dev/null | tail -n 30 | cut -c1-300
    done
  fi
  fail=1
done
exit $fail
