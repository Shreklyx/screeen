#!/usr/bin/env bash
# The Mac app's window on a real server that wants accounts (REQUIRE_ACCOUNT): a new account with no sharing password,
# signing out and in, the account's other computer under Gépek, pairing with its link, control – and the sign-out that
# ends it. The window is not shown, the keychain is not touched.
# Run from the project root: [SCREEEN_SERVER_BINARY=…] bash native/tests/mac_account_session.sh BUILD_DIR [HTTP_PORT] [UDP_PORT] [PICTURES]
set -eu
B=${1:-build}
port=${2:-8160}
udp=${3:-3560}
srv="http://127.0.0.1:$port"
dir=$(mktemp -d "${TMPDIR:-/tmp}/ss-mac-account.XXXXXX")
cleanup() {
  for pid in $(jobs -pr); do kill "$pid" 2>/dev/null || true; done
  if [ -n "${KEEP:-}" ]; then echo "logs: $dir"; else rm -rf "$dir"; fi
}
trap cleanup EXIT
test=$(find "$B" -name mac_account_panel_test -type f | head -1)
mkdir "$dir/data"
server=(node server/server.js)
[ -z "${SCREEEN_SERVER_BINARY:-}" ] || server=("$SCREEEN_SERVER_BINARY")
HOST=127.0.0.1 PORT=$port REQUIRE_ACCOUNT=1 REGISTRATION=open DIRECT_PORT=$udp DATA_DIR="$dir/data" "${server[@]}" >"$dir/server.log" 2>&1 &
sleep 1.5
"$B/ss-cli" account --server "$srv" --register "anna:jelszo-12345" --token-file "$dir/pc.token" --seconds 2 >"$dir/register.log"
[ -s "$dir/pc.token" ] || { echo "no account:"; cat "$dir/register.log" "$dir/server.log"; exit 1; }
"$B/ss-cli" host --server "$srv" --account-token-file "$dir/pc.token" --computer "Irodai gép:windows" --device-key "$dir/pc.key" --device-name "Irodai gép" \
  --trust-file "$dir/trusted" --kind remote --pattern --allow-pairing 60 --approve-pairing --pair-answer-delay-ms 300 --seconds 90 >"$dir/pc.log" &
for _ in {1..50}; do grep -q '^ROOM ' "$dir/pc.log" && break; sleep 0.1; done
room=$(awk '/^ROOM /{print $2; exit}' "$dir/pc.log")
[ -n "$room" ] || { echo "no room:"; cat "$dir/pc.log" "$dir/server.log"; exit 1; }
if ! "$test" --live "$srv" "$room" ${4:+"$4"}; then
  echo "--- the computer saw:"; grep EVENT "$dir/pc.log" | tail -15 || true
  echo "--- the server:"; tail -15 "$dir/server.log"
  exit 1
fi
