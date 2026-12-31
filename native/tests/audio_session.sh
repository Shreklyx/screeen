#!/usr/bin/env bash
# Opus for gaming, end to end (the server, a native sharer, native viewers – ss-cli): an Opus session's viewer
# gets only Opus, a FLAC viewer of the same sharer at the same time only FLAC (bit for bit); the sharer's list
# says which each gets; "auto" gives Opus only in gaming sessions (a paired device); lost packets come back
# from the copies; and what is played – through the apps' own buffer, to a pretended output – has the left tone on the
# left and the right one on the right, whatever the sharer's clock says. Usage: [SCREEEN_SERVER_BINARY=…] native/tests/audio_session.sh BUILD_DIR [HTTP_PORT] [UDP_PORT]
set -u
B=${1:-build}
PORT=${2:-8130}
UDP=${3:-3530}
cli="$B/ss-cli"
srv="http://127.0.0.1:$PORT"
h265=native/tests/data/test.h265
dir=$(mktemp -d); [ -n "${KEEP:-}" ] && echo "logs: $dir"
fail=0
ok() { echo "ok - $1"; }
bad() { echo "not ok - $1"; fail=1; }
check() { node -e "const r=JSON.parse(require('fs').readFileSync('$1','utf8').split('\n').find(l=>l.startsWith('RESULT ')).slice(7)); process.exit(($2)?0:1)" 2>/dev/null; }
result() { grep '^RESULT' "$1" | cut -c1-400; }
code_of() { for i in $(seq 1 60); do grep -q '^CODE' "$1" 2>/dev/null && break; sleep 0.1; done; grep '^CODE' "$1" | awk '{print $2}'; }
room_of() { grep '^ROOM' "$1" | awk '{print $2}'; }
dev_of() { grep '^DEVICE' "$1" | head -1 | awk '{print $2}'; }

if [ -n "${SCREEEN_SERVER_BINARY:-}" ]; then
  HOST=127.0.0.1 PORT=$PORT HOST_PASSWORD=ci DIRECT_PORT=$UDP "$SCREEEN_SERVER_BINARY" > "$dir/server.log" 2>&1 &
else
  PORT=$PORT HOST_PASSWORD=ci DIRECT_PORT=$UDP node server/server.js > "$dir/server.log" 2>&1 &
fi
server=$!
trap 'kill $server 2>/dev/null; [ -n "${KEEP:-}" ] || rm -rf "$dir"' EXIT
sleep 1.5

# 1. a sharer that sends Opus (--audio opus): an Opus viewer and a FLAC-only viewer at the same time
"$cli" host --server $srv --password ci --hevc $h265 --tone --audio opus --seconds 12 --log-viewers > "$dir/o-host.log" &
h=$!; c=$(code_of "$dir/o-host.log")
"$cli" view --server $srv --code "$c" --seconds 6 --hevc --opus --verify-tone > "$dir/o-opus.log" &
v1=$!
"$cli" view --server $srv --code "$c" --seconds 6 --hevc --verify-tone > "$dir/o-flac.log"
o2=$?
wait $v1; o1=$?
check "$dir/o-opus.log" "r.opusDecoded>1500 && r.opusBad===0 && r.lossless===0 && r.opusSnr>=15 && r.hevcFrames>100" && [ $o1 = 0 ] \
  && ok "Opus viewer: only Opus, decoded, the tone at $(node -e "console.log(JSON.parse(require('fs').readFileSync('$dir/o-opus.log','utf8').split('\n').find(l=>l.startsWith('RESULT ')).slice(7)).opusSnr)") dB SNR" \
  || bad "Opus viewer: $(result "$dir/o-opus.log")"
check "$dir/o-flac.log" "r.lossless>1000 && !r.losslessBad && r.opusPackets===0 && r.hevcFrames>100" && [ $o2 = 0 ] \
  && ok "FLAC viewer of the same sharer: only FLAC, bit for bit" || bad "FLAC viewer: $(result "$dir/o-flac.log")"
grep -q '"audio":"opus"' "$dir/o-host.log" && grep -q '"audio":"flac","audioWhy"' "$dir/o-host.log" \
  && ok "the sharer's list says which sound each viewer gets (and why not Opus)" || bad "viewers list: $(grep -o '"audio[^,]*' "$dir/o-host.log" | sort | uniq -c)"
wait $h

# 2. lost packets: every 7th Opus packet lost on its way – each comes back from the next one's copy
"$cli" host --server $srv --password ci --hevc $h265 --tone --audio opus --seconds 8 > "$dir/l-host.log" &
h=$!; c=$(code_of "$dir/l-host.log")
"$cli" view --server $srv --code "$c" --seconds 5 --hevc --opus --verify-tone --drop-opus 7 > "$dir/l-view.log"
check "$dir/l-view.log" "r.opusRecovered>150 && r.opusSnr>=15 && r.opusBad===0" \
  && ok "lost Opus packets decoded from the copies ($(node -e "console.log(JSON.parse(require('fs').readFileSync('$dir/l-view.log','utf8').split('\n').find(l=>l.startsWith('RESULT ')).slice(7)).opusRecovered)"))" || bad "loss: $(result "$dir/l-view.log")"
wait $h

# 3. "auto" (the default): a screen-sharing room keeps FLAC, even for a viewer that plays Opus
"$cli" host --server $srv --password ci --hevc $h265 --tone --seconds 7 > "$dir/a-host.log" &
h=$!; c=$(code_of "$dir/a-host.log")
"$cli" view --server $srv --code "$c" --seconds 4 --hevc --opus --verify-tone > "$dir/a-view.log"
check "$dir/a-view.log" "r.lossless>500 && !r.losslessBad && r.opusPackets===0" && ok "auto, screen sharing: lossless FLAC" || bad "auto screen: $(result "$dir/a-view.log")"
wait $h

# 4. "auto" in a gaming room: the paired device gets Opus
hostKey="$dir/host.key"; padKey="$dir/pad.key"; trust="$dir/trusted.txt"; : > "$trust"
"$cli" host --server $srv --password ci --hevc $h265 --tone --seconds 20 --kind gaming --device-key "$hostKey" --device-name "Gamer PC" \
  --trust-file "$trust" --allow-pairing 15 --approve-pairing > "$dir/g-host.log" &
h=$!; c=$(code_of "$dir/g-host.log"); room=$(room_of "$dir/g-host.log"); hostDev=$(dev_of "$dir/g-host.log")
"$cli" view --server $srv --code "$room" --seconds 4 --kind gaming --device-key "$padKey" --device-name "Laptop" --trust-file "$dir/pad-trusted.txt" --hevc --opus --pair > "$dir/g-pair.log"
"$cli" view --server $srv --code "$c" --seconds 5 --kind gaming --device-key "$padKey" --expect-host "$hostDev" --hevc --opus --verify-tone > "$dir/g-view.log"
check "$dir/g-view.log" "r.opusDecoded>1000 && r.opusSnr>=15 && r.lossless===0 && r.hevcFrames>50" && ok "auto, gaming: the paired device gets Opus" || bad "gaming: $(result "$dir/g-view.log")"
wait $h

# 5. heard, not only received: a sharer that tells the time since 1970 (every Windows app up to 2.2.155 – its viewers threw
# all of its sound away for four weeks, while packets, format and checksums were all right), FLAC and Opus, at two rates
"$cli" host --server $srv --password ci --hevc $h265 --tone --clock-1970 --audio opus --seconds 9 > "$dir/w-host.log" &
h=$!; c=$(code_of "$dir/w-host.log")
"$cli" view --server $srv --code "$c" --seconds 5 --hevc --verify-tone --play 48000 > "$dir/w-flac.log" &
v1=$!
"$cli" view --server $srv --code "$c" --seconds 5 --hevc --verify-tone --play 96000 > "$dir/w-flac96.log" &
v2=$!
"$cli" view --server $srv --code "$c" --seconds 5 --hevc --opus --verify-tone --play 48000 > "$dir/w-opus.log"
o3=$?; wait $v1; o1=$?; wait $v2; o2=$?
heard="r.played.refused===0 && Math.abs(r.played.left-0.5)<0.02 && Math.abs(r.played.right-0.3)<0.02 && r.played.across<0.01"
for k in "flac $o1 FLAC" "flac96 $o2 FLAC, a 96 kHz output" "opus $o3 Opus"; do
  set -- $k; f=$1 e=$2; shift 2
  check "$dir/w-$f.log" "$heard" && [ "$e" = 0 ] && ok "a sharer's clock that began in 1970: heard, left and right ($*)" || bad "a clock from 1970 ($*): $(grep -o '"played":{[^}]*}' "$dir/w-$f.log")"
done
wait $h

# 6. what the sharing computer says of its sound arrives, and in its order: a viewer that is there hears each change, one that
# comes later the last word; to the viewer it is what it knows of that side – and nothing at all from an older sharer
"$cli" host --server $srv --password ci --hevc $h265 --sound "starting,3=failed:busy:0x8889000A,5=silent:elsewhere,6.5=off" --seconds 11 > "$dir/s-host.log" &
h=$!; c=$(code_of "$dir/s-host.log")
"$cli" view --server $srv --code "$c" --seconds 8 --hevc > "$dir/s-view.log" &
v1=$!
sleep 6.5; "$cli" view --server $srv --code "$c" --seconds 3 --hevc > "$dir/s-late.log"; wait $v1
said() { grep '"type":"sound"' "$1" | sed 's/^EVENT //' | node -e "console.log(require('fs').readFileSync(0,'utf8').trim().split('\n').filter(Boolean).map(JSON.parse).map((e)=>[e.state,e.step,e.code,e.elsewhere&&'elsewhere'].filter(Boolean).join(':')).filter(Boolean).join(' '))"; } # (at the end: "", no connection)
[ "$(said "$dir/s-view.log")" = "starting failed:busy:0x8889000A silent:elsewhere off" ] && ok "what the sharer says of its sound: every change, in its order" || bad "sound states: $(said "$dir/s-view.log")"
[ "$(said "$dir/s-late.log")" = "off" ] && ok "… and one that comes later hears the last word" || bad "sound states, late: $(said "$dir/s-late.log")"
[ "$(said "$dir/w-opus.log")" = "on" ] && ok "… and that it is on, where there is sound" || bad "sound states, with sound: $(said "$dir/w-opus.log")"
wait $h

[ $fail = 0 ] && echo "audio sessions: all passed" || echo "audio sessions: FAILED"
exit $fail
