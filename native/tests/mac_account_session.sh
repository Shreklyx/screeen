#!/usr/bin/env bash
# The Mac app's window on a real server that wants accounts (REQUIRE_ACCOUNT): a new account with no sharing password,
# signing out and in, the account's other computer under Gépek, pairing with its link, control – and the sign-out that
# ends it. Then the account's devices (a yes, a removal), its security (an authenticator app, another password), a sharing
# with an invitation's code to type, the permanent room given up. Files copied both ways in between, in folders of the
# test's own; one clipboard for the two (neither is this Mac's). The window is not shown, the keychain is not touched, and no
# picture of this Mac is taken.
# Run from the project root: [SCREEEN_SERVER_BINARY=…] bash native/tests/mac_account_session.sh BUILD_DIR [HTTP_PORT] [UDP_PORT] [PICTURES]
set -eu
B=${1:-build}
port=${2:-8160}
udp=${3:-3560}
srv="http://127.0.0.1:$port"
dir=$(mktemp -d "${TMPDIR:-/tmp}/ss-mac-account.XXXXXX")
cleanup() {
  for pid in $(jobs -pr); do kill "$pid" 2>/dev/null || true; done
  rm -f "$HOME/Library/Preferences/ss-mac-account-$port.plist" # (its settings: the test has emptied them, macOS leaves the file)
  if [ -n "${KEEP:-}" ]; then echo "logs: $dir"; else rm -rf "$dir"; fi
}
trap cleanup EXIT
test="$dir/ss-mac-account-$port" # (macOS keeps a program's settings under its name: one of this run's own)
cp "$(find "$B" -name mac_account_panel_test -type f | head -1)" "$test"
mkdir "$dir/data"
server=(node server/server.js)
[ -z "${SCREEEN_SERVER_BINARY:-}" ] || server=("$SCREEEN_SERVER_BINARY")
HOST=127.0.0.1 PORT=$port REQUIRE_ACCOUNT=1 REGISTRATION=open DIRECT_PORT=$udp DATA_DIR="$dir/data" "${server[@]}" >"$dir/server.log" 2>&1 &
sleep 1.5
"$B/ss-cli" account --server "$srv" --register "anna:jelszo-12345" --device-key "$dir/pc.key" --device-name "Irodai gép" --token-file "$dir/pc.token" --seconds 1 >"$dir/register.log"
[ -s "$dir/pc.token" ] || { echo "no account:"; cat "$dir/register.log" "$dir/server.log"; exit 1; }
mkdir "$dir/kozos" "$dir/olvas" # (the folders that its owner allows: one both ways, one only to be copied from)
head -c 3000000 /dev/urandom >"$dir/kozos/Nyári képek.zip"
real=$(cd "$dir" && pwd -P)
mkfifo "$dir/pc.in" # (what its owner and its user do there: said by the test, too)
exec 7<>"$dir/pc.in"
printf '{"policy":{"files":true,"clipboard":true,"places":[{"id":"k","name":"Közös","path":"%s","read":true,"write":true},{"id":"o","name":"Csak innen","path":"%s","read":true,"write":false}]}}\n' \
  "$real/kozos" "$real/olvas" >&7
"$B/ss-cli" host --server "$srv" --account-token-file "$dir/pc.token" --computer "Irodai gép:windows" --device-key "$dir/pc.key" --device-name "Irodai gép" \
  --trust-file "$dir/trusted" --kind remote --pattern --allow-pairing 60 --approve-pairing --pair-answer-delay-ms 300 --files "$dir/pc-notes" --clip --log-input --seconds 110 <"$dir/pc.in" >"$dir/pc.log" &
for _ in {1..50}; do grep -q '^ROOM ' "$dir/pc.log" && break; sleep 0.1; done
room=$(awk '/^ROOM /{print $2; exit}' "$dir/pc.log")
[ -n "$room" ] || { echo "no room:"; cat "$dir/pc.log" "$dir/server.log"; exit 1; }
export SS_CLI="$(cd "$(dirname "$B/ss-cli")" && pwd)/ss-cli" SS_DIR="$dir" # (the account's other devices, played by the test)
if ! "$test" --live "$srv" "$room" ${4:+"$4"}; then
  echo "--- the computer saw:"; grep EVENT "$dir/pc.log" | tail -6 | cut -c1-600 || true
  echo "--- the server:"; tail -15 "$dir/server.log"
  exit 1
fi
