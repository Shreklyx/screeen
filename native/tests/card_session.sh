#!/usr/bin/env bash
# The test card shared, watched and clicked between two clients that know each other, over every route.
#   lossless  each picture has to be exactly the card it says it is, and each click has to show on a picture
#   hevc      the same through this computer's own encoder and decoder, as the app uses them (card_codec.h): the order,
#             the clicks, and how close each picture came to the card. Where there is none it says so and does not pass
#             for a test (exit 3 with that part alone).
# Run from the project root: bash native/tests/card_session.sh BUILD_DIR [HTTP_PORT] [UDP_PORT] [lossless|hevc]
set -eu
cli="${1:-build}/ss-cli"
port=${2:-8180}
udp=${3:-3580}
parts=${4:-lossless hevc}
run="run-card-session"
dir=$(mktemp -d "${TMPDIR:-/tmp}/ss-card.XXXXXX")
cleanup() {
  for pid in $(jobs -pr); do kill "$pid" 2>/dev/null || true; done
  if [ -n "${KEEP:-}" ]; then echo "logs: $dir"; else rm -rf "$dir"; fi
}
trap cleanup EXIT
HOST=127.0.0.1 PORT=$port HOST_PASSWORD=ci DIRECT_PORT=$udp node server/server.js >"$dir/server.log" 2>&1 &
sleep 1
node - "$dir" <<'JS'
const crypto = require("node:crypto"), fs = require("node:fs"), dir = process.argv[2];
const make = () => crypto.generateKeyPairSync("x25519"), raw = (k, part) => Buffer.from(k.export({ format: "jwk" })[part], "base64url").toString("base64");
const a = make(), b = make();
fs.writeFileSync(dir + "/host.key", Buffer.from(raw(a.privateKey, "d"), "base64"), { mode: 0o600 });
fs.writeFileSync(dir + "/view.key", Buffer.from(raw(b.privateKey, "d"), "base64"), { mode: 0o600 });
fs.writeFileSync(dir + "/host.trust", raw(b.publicKey, "x") + " viewer\n");
fs.writeFileSync(dir + "/view.trust", raw(a.publicKey, "x") + " host\n");
JS
skipped=
for part in $parts; do
  encode= decode=
  if [ "$part" = hevc ]; then encode=--encode decode=--decode; fi
  "$cli" host --server "http://127.0.0.1:$port" --password ci --card "$run" $encode --fps 60 --kind remote --seconds 40 \
    --device-key "$dir/host.key" --trust-file "$dir/host.trust" --device-name megosztó >"$dir/host-$part" &
  host=$!
  for _ in {1..50}; do grep -q '^CODE ' "$dir/host-$part" && break; kill -0 "$host" 2>/dev/null || break; sleep 0.1; done
  if ! grep -q '^CODE ' "$dir/host-$part"; then
    status=0; wait "$host" || status=$?
    tail -2 "$dir/host-$part"
    [ "$status" = 3 ] || exit 1
    echo "$part: not run, this computer has no such encoder"
    skipped=1
    continue
  fi
  code=$(awk '/^CODE /{print $2; exit}' "$dir/host-$part")
  for route in --no-relay --relay --tcp; do
    "$cli" view --server "http://127.0.0.1:$port" --kind remote --code "$code" --verify-card "$run" $decode --clicks 40 --seconds 8 $route \
      --device-key "$dir/view.key" --trust-file "$dir/view.trust" --device-name néző >"$dir/view-$part$route" || { tail -3 "$dir/view-$part$route"; exit 1; }
  done
  kill -INT "$host"; wait "$host" || true
  node - "$dir" "$part" <<'JS'
const fs = require("node:fs"), assert = require("node:assert/strict"), [, , dir, part] = process.argv;
const found = (file, word) => JSON.parse(fs.readFileSync(`${dir}/${file}`, "utf8").match(new RegExp(`^${word} (.*)$`, "m"))[1]);
let clicks = 0;
for (const route of ["--no-relay", "--relay", "--tcp"]) {
  const r = found(`view-${part}${route}`, "RESULT"), { card, clicks: c } = r;
  let text = `${part.padEnd(8)} ${route.slice(2).padEnd(8)} ${card.fresh} pictures, ${card.fps.toFixed(1)}/s, missed ${card.missed}, longest wait ${Math.round(card.longestMs)} ms; click to picture p50 ${c.p50} p95 ${c.p95} ms (${c.answered})`;
  if (part === "hevc") text += `; painted to drawn p50 ${r.shown.p50} p95 ${r.shown.p95} ms; text ${r.quality.textDbMedian} dB (worst ${r.quality.textDbWorst}), colours off by ${r.quality.chartWorst}`;
  console.log(text);
  assert.equal(card.foreign + card.unreadable + card.back + card.torn, 0);
  assert.ok(card.fresh > (process.env.CI ? 60 : 300), `${card.fresh} pictures`); // (a runner on GitHub has little to spare)
  assert.equal(c.lost, 0);
  assert.equal(c.answered, 40);
  if (part === "hevc") {
    assert.ok(r.decoder.hardware, "the decoder is not the hardware's");
    assert.equal(r.decoder.rejected, 0);
    assert.ok(r.quality.n >= 10 && r.quality.textDbMedian > 30 && r.quality.chartWorst < 8, JSON.stringify(r.quality));
  } else {
    assert.equal(r.pixelErrors, 0);
    assert.equal(card.again, 0);
  }
  clicks += c.answered;
}
const input = found(`host-${part}`, "INPUT");
assert.equal(input.buttonDown, clicks);
assert.equal(input.buttonUp, clicks);
if (part === "hevc") console.log("encoder ", JSON.stringify(found("host-hevc", "ENCODER")));
JS
done
if [ -n "$skipped" ]; then
  [ "$parts" != hevc ] || exit 3
fi
echo "card session ok"
