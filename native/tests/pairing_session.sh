#!/usr/bin/env bash
# Synthetic pairing with two viewers and an owner who takes time to answer. A question that cannot be answered any
# more has to be taken back (pair-closed), or the owner's app would leave it on the screen.
# Run from the project root: bash native/tests/pairing_session.sh BUILD_DIR [HTTP_PORT] [UDP_PORT]
# SCREEEN_PAIR_VIEWER can point at an earlier ss-cli to check compatibility.
set -eu
cli="${1:-build}/ss-cli"
viewer="${SCREEEN_PAIR_VIEWER:-$cli}"
port=${2:-8132}
udp=${3:-3532}
srv="http://127.0.0.1:$port"
dir=$(mktemp -d "${TMPDIR:-/tmp}/ss-pair.XXXXXX")
cleanup() {
  for pid in $(jobs -pr); do kill "$pid" 2>/dev/null || true; done
  if [ -n "${KEEP:-}" ]; then echo "logs: $dir"; else rm -rf "$dir"; fi
}
trap cleanup EXIT
HOST=127.0.0.1 PORT=$port HOST_PASSWORD=ci DIRECT_PORT=$udp node server/server.js >"$dir/server.log" 2>&1 &
sleep 1
for scenario in approve expire disconnect lock; do
  window=10; delay=1000; first=4; lock=0
  if [ "$scenario" = expire ]; then window=2; delay=2400; fi
  if [ "$scenario" = disconnect ]; then first=1; delay=1400; fi
  if [ "$scenario" = lock ]; then lock=3; delay=3400; fi
  d="$dir/$scenario"; mkdir "$d"
  "$cli" host --server "$srv" --password ci --pattern --kind remote --seconds 6 \
    --device-key "$d/host.key" --trust-file "$d/trusted" --allow-pairing "$window" --approve-pairing \
    --pair-answer-delay-ms "$delay" --lock-at "$lock" --device-name "$(printf '%063d' 0)őű" >"$d/host" &
  host=$!
  for _ in {1..50}; do grep -q '^ROOM ' "$d/host" && break; sleep 0.1; done
  room=$(awk '/^ROOM /{print $2; exit}' "$d/host")
  if [ -z "$room" ]; then cat "$dir/server.log" >&2; exit 1; fi
  "$viewer" view --server "$srv" --kind remote --device-key "$d/a.key" --device-name A --code "$room" --pair --seconds "$first" >"$d/a" &
  a=$!
  for _ in {1..50}; do grep -q '"type":"pair-request"' "$d/host" && break; sleep 0.05; done
  "$cli" view --server "$srv" --kind remote --device-key "$d/b.key" --device-name B --code "$room" --pair --seconds 4 >"$d/b" &
  b=$!
  wait "$a"; wait "$b"; wait "$host"
  node - "$d" "$scenario" <<'JS'
const [dir, scenario] = process.argv.slice(2);
const assert = require("node:assert/strict");
const fs = require("node:fs");
const read = f => fs.readFileSync(dir + "/" + f, "utf8").trim().split("\n");
const host = read("host");
const events = lines => lines.filter(l => l.startsWith("EVENT ")).map(l => JSON.parse(l.slice(6)));
const pub = lines => lines.find(l => l.startsWith("DEVICE ")).split(" ")[1];
const lines = [read("a"), read("b")];
const over = { expire: "expired", lock: "locked" }[scenario]; // (pairing itself ended, for both viewers)
const approved = over ? [] : scenario === "disconnect" ? [1] : [0, 1];
const prompts = events(host).filter(e => e.type === "pair-request");
const stored = events(host).filter(e => e.type === "paired");
assert.equal(prompts.length, over ? 1 : 2);
assert.equal(new Set(prompts.map(p => p.id)).size, prompts.length);
assert.ok(prompts.every(p => p.id && p.viewerId && p.id !== p.viewerId));
assert.equal(host.filter(l => l === "PAIR-ANSWER").length, prompts.length);
assert.equal(stored.length, approved.length);
if (scenario === "approve") {
  assert.deepEqual(events(host).filter(e => ["pair-request","paired"].includes(e.type)).map(e => e.type),
                   ["pair-request","paired","pair-request","paired"]);
}
// the question that could not be answered any more was taken back: once, before its late answer or the next question
const taken = events(host).filter(e => e.type === "pair-closed");
assert.deepEqual(taken.map(e => [e.id, e.why]),
                 scenario === "approve" ? [] : [[prompts[0].id, over ?? "gone"]]);
if (taken.length) {
  const at = host.findIndex(l => l.startsWith("EVENT ") && JSON.parse(l.slice(6)).type === "pair-closed");
  assert.ok(at < host.indexOf("PAIR-ANSWER"));
  if (!over) assert.ok(at < host.findIndex(l => l.startsWith("EVENT ") && JSON.parse(l.slice(6)).id === prompts[1].id));
}
const trust = fs.existsSync(dir + "/trusted") ? read("trusted") : [];
assert.equal(trust.length, approved.length);
for (const [i, log] of lines.entries()) {
  const paired = events(log).filter(e => e.type === "paired");
  const expected = approved.includes(i);
  assert.equal(paired.length, expected ? 1 : 0);
  assert.equal(trust.some(t => t.split(" ")[0] === pub(log)), expected);
  if (expected) {
    const req = prompts.find(p => p.pub === pub(log));
    assert.equal(paired[0].pub, pub(host));
    assert.equal(paired[0].name, "0".repeat(63));
    assert.equal(paired[0].code, req.code);
    assert.equal(stored.find(p => p.pub === pub(log)).code, req.code);
    assert.ok(JSON.parse(log.find(l => l.startsWith("RESULT ")).slice(7)).frames > 0);
  } else if (over) {
    assert.ok(events(log).some(e => e.type === "pair-error" && e.why === "closed"));
  }
}
console.log("ok - pairing", scenario);
JS
done
