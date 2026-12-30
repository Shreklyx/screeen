#!/usr/bin/env bash
# The Windows app's screens on a real server (native/windows/test/live_test.cpp): drawn and pressed on this Mac, with the
# app's own engine behind them. The account "anna" (jelszo-12345) is there, and its computer shares its desktop for the
# account's own devices. A local simulation: the Windows around the screens is a stand-in.
# Run from the project root: [SCREEEN_SERVER_BINARY=…] bash native/tests/windows_screens_session.sh BUILD_DIR [HTTP_PORT] [UDP_PORT] [PICTURES]
set -eu
B=${1:-build}
port=${2:-8180}
udp=${3:-3580}
srv="http://127.0.0.1:$port"
dir=$(mktemp -d "${TMPDIR:-/tmp}/ss-windows-screens.XXXXXX")
cleanup() {
  for pid in $(jobs -pr) $(cat "$dir/pids" 2>/dev/null); do kill "$pid" 2>/dev/null || true; done
  if [ -n "${KEEP:-}" ]; then echo "logs: $dir"; else rm -rf "$dir"; fi
}
trap cleanup EXIT
test=$(find "$B" -name windows_live_test -type f | head -1)
[ -n "$test" ] || { echo "windows_live_test is not built (it is, on a Mac)"; exit 1; }
mkdir "$dir/data"
server=(node server/server.js)
[ -z "${SCREEEN_SERVER_BINARY:-}" ] || server=("$SCREEEN_SERVER_BINARY")
HOST=127.0.0.1 PORT=$port REQUIRE_ACCOUNT=1 REGISTRATION=open DIRECT_PORT=$udp DATA_DIR="$dir/data" "${server[@]}" >"$dir/server.log" 2>&1 &
sleep 1.5
export SS_CLI="$(cd "$(dirname "$B/ss-cli")" && pwd)/ss-cli" SS_DIR="$dir"
cd_cli() { (cd "$dir" && exec "$SS_CLI" "$@"); }
cd_cli account --server "$srv" --register "anna:jelszo-12345" --device-key pc.key --device-name "Irodai gép" --token-file pc.token --seconds 1 >"$dir/register.log"
[ -s "$dir/pc.token" ] || { echo "no account:"; cat "$dir/register.log" "$dir/server.log"; exit 1; }
"$SS_CLI" host --server "$srv" --account-token-file "$dir/pc.token" --computer "Irodai gép:windows" --device-key "$dir/pc.key" --device-name "Irodai gép" \
  --trust-file "$dir/trusted" --kind remote --pattern --own-devices --unattended --always-on --seconds 90 >"$dir/pc.log" &
for _ in {1..50}; do grep -q '^ROOM ' "$dir/pc.log" && break; sleep 0.1; done
grep -q '^ROOM ' "$dir/pc.log" || { echo "no room:"; cat "$dir/pc.log" "$dir/server.log"; exit 1; }
if ! "$test" "$srv" ${4:+"$4"}; then
  echo "--- the computer saw:"; grep EVENT "$dir/pc.log" | tail -6 | cut -c1-600 || true
  echo "--- the server:"; tail -15 "$dir/server.log"
  exit 1
fi
