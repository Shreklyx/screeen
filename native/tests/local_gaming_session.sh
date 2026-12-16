#!/usr/bin/env bash
# Synthetic video/audio and input counters only. Run from the project root.
set -eu
cli="${1:-build}/ss-cli"
port=${2:-8142}
udp=${3:-3642}
server=http://127.0.0.1:$port
tmp=$(mktemp -d "${TMPDIR:-/tmp}/screeen-local.XXXXXX")
HOST=127.0.0.1 PORT=$port HOST_PASSWORD=ci DIRECT_PORT=$udp node server/server.js >"$tmp/server" 2>&1 &
pid=$!
cleanup() {
  kill "$pid" 2>/dev/null || true
  if [ -n "${host:-}" ]; then kill "$host" 2>/dev/null || true; fi
  rm -rf "$tmp"
}
trap cleanup EXIT
sleep 1
kill -0 "$pid"
"$cli" host --server "$server" --password ci --kind local-gaming --hevc native/tests/data/test.h265 --tone --seconds 10 >"$tmp/host" &
host=$!
code=''
for i in {1..50}; do
  code=$(awk '/^ROOM /{print $2;exit}' "$tmp/host")
  if [ -n "$code" ]; then break; fi
  sleep 0.1
done
test -n "$code"
"$cli" view --server "$server" --follow-kind --code "$code" --seconds 5 --control 50 --hevc --opus --verify-tone >"$tmp/view"
wait "$host"
host=''
node - "$tmp" <<'JS'
const {readFileSync}=require('node:fs'), assert=require('node:assert/strict');
const read = f=>readFileSync(process.argv[2]+'/'+f,'utf8').split('\n');
const field=(file,prefix)=>JSON.parse(read(file).find(l=>l.startsWith(prefix+' ')).slice(prefix.length+1));
const result=field('view','RESULT');
assert.equal(result.control,'denied');
assert.equal(result.inputSent,0);
assert.equal(field('host','INPUT').events,0);
assert.ok(result.hevcFrames>50);
assert.ok(result.opusDecoded>300);
assert.equal(result.opusBad,0);
console.log('Local play passed', result.hevcFrames,'HEVC frames,',result.opusDecoded,'Opus packets, no remote input');
JS
