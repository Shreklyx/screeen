#!/usr/bin/env bash
# „Indítás és BIOS” in the Mac app, on a real server: what the account's Windows computer says of itself, a restart asked for
# in the app – that computer's program is ended in the middle and started again, as its system would – and followed in the
# window that stays open until its picture is back, by itself, with no second request, no new room and no pairing; the start
# into its firmware's menu; the same without its desktop, over a connection that takes neither picture nor sound.
# The computer is made up (ss-cli --machine): nothing is started again here, and nothing of this Mac is looked up. The app's
# window is not shown, the keychain is not touched.
# Run from the project root: [SCREEEN_SERVER_BINARY=…] bash native/tests/mac_start_session.sh BUILD_DIR [HTTP_PORT] [UDP_PORT] [PICTURES]
set -eu
B=${1:-build}
port=${2:-8168}
udp=${3:-3568}
srv="http://127.0.0.1:$port"
dir=$(mktemp -d "${TMPDIR:-/tmp}/ss-mac-start.XXXXXX")
cleanup() {
  touch "$dir/over"
  for pid in $(jobs -pr); do pkill -P "$pid" 2>/dev/null || true; kill "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; done
  rm -f "$HOME/Library/Preferences/ss-mac-start-$port.plist" # (its settings: the test has emptied them, macOS leaves the file)
  if [ -n "${KEEP:-}" ]; then echo "logs: $dir"; else rm -rf "$dir"; fi
}
trap cleanup EXIT
test="$dir/ss-mac-start-$port" # (macOS keeps a program's settings under its name: one of this run's own)
cp "$(find "$B" -name mac_account_panel_test -type f | head -1)" "$test"
mkdir "$dir/data"
server=(node server/server.js)
[ -z "${SCREEEN_SERVER_BINARY:-}" ] || server=("$SCREEEN_SERVER_BINARY")
HOST=127.0.0.1 PORT=$port REQUIRE_ACCOUNT=1 REGISTRATION=open DIRECT_PORT=$udp DATA_DIR="$dir/data" "${server[@]}" >"$dir/server.log" 2>&1 &
sleep 1.5
"$B/ss-cli" account --server "$srv" --register "anna:jelszo-12345" --device-key "$dir/pc.key" --device-name "Irodai gép" --token-file "$dir/pc.token" --seconds 1 >"$dir/register.log"
[ -s "$dir/pc.token" ] || { echo "no account:"; cat "$dir/register.log" "$dir/server.log"; exit 1; }
cat >"$dir/gep.json" <<'JSON'
{"maker":"GYARTO","model":"Gep 1","board":"Lap 1","biosMaker":"GYARTO","biosVersion":"1.2","biosDate":"05/12/2026","boot":"uefi","secure":true,"right":true,"firmware":true,
 "service":"running","startedBy":"button","power":{"s3":true,"s4":true,"hiber":true,"s0ix":false,"fast":false},"console":{"amt":false,"controller":false},
 "nets":[{"name":"Ethernet","mac":"A4:BB:6D:01:02:03","kind":"wire","up":true,"can":true,"armed":true,"v4":["192.168.7.0/24"]}]}
JSON
# The computer, as often as it starts: always the same room, which it goes back into. Each start has a log of its own.
pc() {
  local n=1 again=() code=0
  while [ ! -e "$dir/over" ]; do
    printf '{"policy":{"files":false,"clipboard":false,"places":[]}}\n' >"$dir/pc.in"
    code=0
    "$B/ss-cli" host --server "$srv" --account-token-file "$dir/pc.token" --computer "Irodai gép:windows" --device-key "$dir/pc.key" --device-name "Irodai gép" --os windows \
      --trust-file "$dir/trusted" --kind remote --pattern --permanent --allow-pairing 60 --approve-pairing --pair-answer-delay-ms 200 --log-viewers --files "$dir/pc-notes" \
      --machine "$dir/gep.json" --restarts 1200 --seconds 110 ${again[@]+"${again[@]}"} <"$dir/pc.in" >"$dir/pc$n.log" || code=$?
    [ "$code" = 75 ] || break # (it was not started again: its time is over)
    again=(--resume "$(awk '/^CODE /{print $2; exit}' "$dir/pc1.log"):$(awk '/^TOKEN /{print $2; exit}' "$dir/pc1.log")")
    n=$((n + 1))
    sleep 8 # (longer than a connection may be silent)
  done
}
pc &
for _ in {1..60}; do grep -q '^ROOM ' "$dir/pc1.log" 2>/dev/null && break; sleep 0.1; done
room=$(awk '/^ROOM /{print $2; exit}' "$dir/pc1.log")
[ -n "$room" ] || { echo "no room:"; cat "$dir/pc1.log" "$dir/server.log"; exit 1; }
export SS_DIR="$dir" SS_CLI=/usr/bin/false
if ! "$test" --live-start "$srv" "$room" ${4:+"$4"}; then
  for log in "$dir"/pc?.log; do echo "--- the computer, $(basename "$log" .log):"; grep -v '^VIEWERS' "$log" | tail -8 | cut -c1-400 || true; done
  echo "--- the server:"; tail -15 "$dir/server.log"
  exit 1
fi
