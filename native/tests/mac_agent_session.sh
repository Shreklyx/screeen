#!/usr/bin/env bash
# The always-available Mac on a real server that wants accounts: the app's agent, signed in with what the app keeps, and the
# account's other devices (ss-cli). Who comes in and what they may do, set in the app – another process – and in force at
# once; its questions; its menu; its room given up in the account; the sign-in that ends, and the new one it takes up.
# Nothing shows on the screen, no picture is taken, no input is made; the keychain and the clipboard are the test's own.
# Run from the project root: [SCREEEN_SERVER_BINARY=…] bash native/tests/mac_agent_session.sh BUILD_DIR [HTTP_PORT] [UDP_PORT]
set -eu
B=${1:-build}
port=${2:-8164}
udp=${3:-3564}
srv="http://127.0.0.1:$port"
dir=$(mktemp -d "${TMPDIR:-/tmp}/ss-mac-agent.XXXXXX")
cleanup() {
  for pid in $(jobs -pr); do kill "$pid" 2>/dev/null || true; done
  rm -f "$HOME/Library/Preferences/ss-mac-agent-$port.plist" # (its settings: the test has emptied them, macOS leaves the file)
  if [ -n "${KEEP:-}" ]; then echo "logs: $dir"; else rm -rf "$dir"; fi
}
trap cleanup EXIT
test="$dir/ss-mac-agent-$port" # (macOS keeps a program's settings under its name: one of this run's own)
cp "$(find "$B" -name mac_agent_test -type f | head -1)" "$test"
mkdir "$dir/data"
server=(node server/server.js)
[ -z "${SCREEEN_SERVER_BINARY:-}" ] || server=("$SCREEEN_SERVER_BINARY")
HOST=127.0.0.1 PORT=$port REQUIRE_ACCOUNT=1 REGISTRATION=open DIRECT_PORT=$udp DATA_DIR="$dir/data" "${server[@]}" >"$dir/server.log" 2>&1 &
for _ in {1..60}; do curl -fs "$srv/healthz" >/dev/null 2>&1 && break; sleep 0.1; done
export SS_CLI="$(cd "$(dirname "$B/ss-cli")" && pwd)/ss-cli" SS_DIR="$dir" # (the account's other devices, played by the test)
if ! "$test" --live "$srv"; then
  echo "--- the agent's log:"; tail -25 "$dir/agent.log"
  echo "--- the server:"; tail -8 "$dir/server.log"
  exit 1
fi
