#!/usr/bin/env bash
# Remote control and its permissions, end to end (the Node server, native sharer and viewers – ss-cli):
#   a watching room never applies input; a control room lets in only devices, applies only a paired device's input;
#   pairing needs the link and the owner's yes; what is held is let go when control ends or the device goes away.
# Usage: [SCREEEN_SERVER_BINARY=server-cpp build] native/tests/control_session.sh BUILD_DIR [HTTP_PORT] [UDP_PORT]
set -u
B=${1:-build}
PORT=${2:-8120}
UDP=${3:-3520}
cli="$B/ss-cli"
srv="http://127.0.0.1:$PORT"
dir=$(mktemp -d); [ -n "${KEEP:-}" ] && echo "logs: $dir"
fail=0
ok() { echo "ok - $1"; }
bad() { echo "not ok - $1"; fail=1; }
json() { node -e "const l=require('fs').readFileSync(0,'utf8').split('\n').find(x=>x.startsWith('$2 '));if(!l)process.exit(3);const j=JSON.parse(l.slice('$2'.length+1));console.log(JSON.stringify(eval('j.'+process.argv[1])))" "$1"; }
code_of() { for i in $(seq 1 60); do grep -q '^CODE' "$1" 2>/dev/null && break; sleep 0.1; done; grep '^CODE' "$1" | awk '{print $2}'; }
room_of() { grep '^ROOM' "$1" | awk '{print $2}'; }
dev_of() { grep '^DEVICE' "$1" | head -1 | awk '{print $2}'; }

# the Node server, or the native one (SCREEEN_SERVER_BINARY)
if [ -n "${SCREEEN_SERVER_BINARY:-}" ]; then
  HOST=127.0.0.1 PORT=$PORT HOST_PASSWORD=ci DIRECT_PORT=$UDP "$SCREEEN_SERVER_BINARY" > "$dir/server.log" 2>&1 &
else
  PORT=$PORT HOST_PASSWORD=ci DIRECT_PORT=$UDP node server/server.js > "$dir/server.log" 2>&1 &
fi
server=$!
trap 'kill $server 2>/dev/null; [ -n "${KEEP:-}" ] || rm -rf "$dir"' EXIT
sleep 1.5

# the devices' keys, and the paired ones in a file
hostKey="$dir/host.key"; phoneKey="$dir/viewer.key"; otherKey="$dir/other.key"; trust="$dir/trusted.txt"; : > "$trust"

# parts that need nothing of each other run at the same time; their lines come in order
parts=()
part() { ( "$1" > "$dir/$1.out" 2>&1 ) & parts+=("$1:$!"); }
done_with() {
  local p
  for p in "${parts[@]}"; do
    wait "${p#*:}"
    cat "$dir/${p%%:*}.out"
    grep -q '^not ok' "$dir/${p%%:*}.out" && fail=1
  done
  parts=()
}

# 1. a watching room: a viewer that sends input anyway (and asks for control) changes nothing at the sharer
watching() {
  "$cli" host --server $srv --password ci --pattern --seconds 9 > "$dir/s-host.log" &
  h=$!; c=$(code_of "$dir/s-host.log")
  "$cli" view --server $srv --code "$c" --seconds 6 --spoof-input > "$dir/s-spoof.log"
  "$cli" view --server $srv --code "$c" --seconds 3 --control 50 > "$dir/s-ask.log"
  wait $h
  [ "$(json events INPUT < "$dir/s-host.log")" = 0 ] && ok "screen room: input sent without control is not applied" || bad "screen room applied input"
  [ "$(json control RESULT < "$dir/s-ask.log")" = '"denied"' ] && ok "screen room: asking for control is refused" || bad "screen room: control $(json control RESULT < "$dir/s-ask.log")"
  [ "$(json frames RESULT < "$dir/s-spoof.log")" -gt 0 ] && ok "screen room: watching still works" || bad "screen room: no picture"
}

# a watching room that stays (for step 5b)
paired_device() {
  "$cli" host --server $srv --password ci --pattern --seconds 40 > "$dir/s2-host.log" &
  h2=$!; sc=$(code_of "$dir/s2-host.log")

  # a control room (remote desktop), its own device key; the paired devices in a file
  "$cli" host --server $srv --password ci --pattern --seconds 40 --kind remote --device-key "$hostKey" --device-name "Gamer PC" \
    --trust-file "$trust" --allow-pairing 30 --approve-pairing > "$dir/r-host.log" &
  h=$!; c=$(code_of "$dir/r-host.log"); room=$(room_of "$dir/r-host.log"); hostDev=$(dev_of "$dir/r-host.log")

  # 2. a guest's code (no device): the server does not let it in
  "$cli" view --server $srv --code "$c" --seconds 2 > "$dir/r-guest.log"
  grep -q '"join-error".*"device"\|"code":"device"' "$dir/r-guest.log" && ok "remote room: a guest without a device is refused by the server" || bad "remote room: guest $(grep EVENT "$dir/r-guest.log" | head -3)"

  # 3. a device that is not paired, with only the code: no picture, no control
  "$cli" view --server $srv --code "$c" --seconds 4 --kind remote --device-key "$otherKey" --spoof-input > "$dir/r-unpaired.log"
  [ "$(json frames RESULT < "$dir/r-unpaired.log")" = 0 ] && ok "remote room: an unpaired device gets no picture" || bad "remote room: unpaired device got frames"

  # 4. pairing: the link (its key) and the owner's yes; the code both sides show is the same
  "$cli" view --server $srv --code "$room" --seconds 6 --kind remote --device-key "$phoneKey" --device-name "MacBook" --trust-file "$dir/phone-trusted.txt" --pair > "$dir/r-pair.log"
  paired=$(grep '^PAIRED' "$dir/r-pair.log" | awk '{print $2}')
  [ "$paired" = "$hostDev" ] && ok "pairing: the viewer has the computer's key" || bad "pairing: viewer got '$paired', host is '$hostDev'"
  grep -q "$(dev_of "$dir/r-pair.log")" "$trust" && ok "pairing: the computer keeps the device's key" || bad "pairing: not kept"
  hc=$(grep '"type":"paired"' "$dir/r-host.log" | sed 's/.*"code":"\([0-9]*\)".*/\1/'); vc=$(grep '"type":"paired"' "$dir/r-pair.log" | sed 's/.*"code":"\([0-9]*\)".*/\1/')
  [ -n "$hc" ] && [ "$hc" = "$vc" ] && ok "pairing: both show the same code ($hc)" || bad "pairing codes '$hc' / '$vc'"

  # 5. the paired device, by code only (no link): picture and control at once; its input applied exactly
  "$cli" view --server $srv --code "$c" --seconds 6 --kind remote --device-key "$phoneKey" --expect-host "$hostDev" --control 500 > "$dir/r-control.log"
  [ "$(json control RESULT < "$dir/r-control.log")" = '"off"' ] && grep -q '"state":"granted"' "$dir/r-control.log" && ok "paired device: control granted (and given back)" || bad "paired device: $(grep '"type":"control"' "$dir/r-control.log")"
  [ "$(json frames RESULT < "$dir/r-control.log")" -gt 0 ] && ok "paired device: picture" || bad "paired device: no picture"

  # 5b. as the apps: the viewer follows the room's kind (no --kind) and knows its computers from its own list
  "$cli" view --server $srv --code "$c" --seconds 4 --follow-kind --device-key "$phoneKey" --trust-file "$dir/phone-trusted.txt" --control 100 > "$dir/r-follow.log"
  grep -q '"kind":"remote"' "$dir/r-follow.log" && [ "$(json control RESULT < "$dir/r-follow.log")" = '"off"' ] && grep -q '"state":"granted"' "$dir/r-follow.log" && ok "the app's way: the room's kind, the computer from the device's own list" || bad "follow-kind: $(grep -E '"joined"|"control"' "$dir/r-follow.log" | head -3)"
  # … and a watching room with that device: just watching, no control
  "$cli" view --server $srv --code "$sc" --seconds 3 --follow-kind --device-key "$phoneKey" --trust-file "$dir/phone-trusted.txt" --control 50 > "$dir/s-follow.log"
  grep -q '"kind":"screen"' "$dir/s-follow.log" && [ "$(json control RESULT < "$dir/s-follow.log")" = '"denied"' ] && [ "$(json frames RESULT < "$dir/s-follow.log")" -gt 0 ] && ok "a paired device in a watching room only watches" || bad "follow-kind in a screen room: $(grep RESULT "$dir/s-follow.log")"

  # 6. the paired device goes away holding a key: the computer lets go of it
  "$cli" view --server $srv --code "$c" --seconds 4 --kind remote --device-key "$phoneKey" --expect-host "$hostDev" --control 200 --hold-at-end --keep-control > "$dir/r-hold.log"

  # 7. someone else's key posing as the computer: the device does not connect (and sends nothing)
  "$cli" view --server $srv --code "$c" --seconds 3 --kind remote --device-key "$phoneKey" --expect-host "$(dev_of "$dir/r-unpaired.log")" --control 50 > "$dir/r-impostor.log"
  [ "$(json frames RESULT < "$dir/r-impostor.log")" = 0 ] && [ "$(json inputSent RESULT < "$dir/r-impostor.log")" = 0 ] && ok "a computer that is not the paired one: nothing sent, nothing shown" || bad "impostor: $(grep RESULT "$dir/r-impostor.log")"
  sleep 1
  kill -INT $h $h2 2>/dev/null; wait $h $h2 2>/dev/null
  # (the host's run ends early: its INPUT line comes when it stops – wait for it)
  for i in $(seq 1 50); do grep -q '^INPUT' "$dir/r-host.log" && break; sleep 0.2; done
  if grep -q '^INPUT' "$dir/r-host.log"; then
    dx=$(json dx INPUT < "$dir/r-host.log"); held=$(json keysHeld INPUT < "$dir/r-host.log")
    # what the paired device sent (steps 5, 5b, 6): every relative step exactly once – nothing from the unpaired
    # device (which sent its own) or the impostor
    want=$(( $(json sentDx RESULT < "$dir/r-control.log") + $(json sentDx RESULT < "$dir/r-follow.log") + $(json sentDx RESULT < "$dir/r-hold.log") ))
    [ "$(json sentDx RESULT < "$dir/r-unpaired.log")" -gt 0 ] || bad "the unpaired device sent nothing (the test proves nothing)"
    [ "$dx" = "$want" ] && ok "the computer applied exactly the paired device's $want mouse steps" || bad "dx $dx (expected $want)"
    [ "$held" = 0 ] && ok "nothing left held on the computer (a key held when the device left was let go)" || bad "keys still held: $held"
    [ "$(json keyDown INPUT < "$dir/r-host.log")" = "$(json keyUp INPUT < "$dir/r-host.log")" ] && ok "every key press has its release" || bad "presses/releases differ"
  else
    bad "the host's INPUT line is missing"
  fi
}

# 8. pairing without the owner's yes: refused
refused_pairing() {
  "$cli" host --server $srv --password ci --pattern --seconds 8 --kind gaming --device-key "$hostKey" --trust-file "$dir/none.txt" --allow-pairing 30 > "$dir/g-host.log" &
  h=$!; c=$(code_of "$dir/g-host.log"); room=$(room_of "$dir/g-host.log")
  "$cli" view --server $srv --code "$room" --seconds 4 --kind gaming --device-key "$otherKey" --pair > "$dir/g-pair.log"
  grep -q '"type":"pair-error","why":"denied"' "$dir/g-pair.log" && ! grep -q '^PAIRED' "$dir/g-pair.log" && ok "pairing: the owner says no – not paired" || bad "pairing without yes: $(grep -E 'pair|PAIRED' "$dir/g-pair.log" | head -3)"
  # 9. pairing with only the code (no link: the server could be in between): refused on the device
  "$cli" view --server $srv --code "$c" --seconds 2 --kind gaming --device-key "$otherKey" --pair > "$dir/g-nolink.log"
  grep -q '"type":"pair-error","why":"insecure"' "$dir/g-nolink.log" && ok "pairing needs the link" || bad "pairing with the code only: $(grep pair "$dir/g-nolink.log" | head -2)"
  wait $h
}

# 10. the screen locked (as the always-available host does when the computer locks): who controls loses it, a
#     request meanwhile is refused, after unlocking control is given again – and no input applied while locked
locked_screen() {
  "$cli" host --server $srv --password ci --pattern --seconds 16 --kind remote --device-key "$hostKey" --trust-file "$trust" --lock-at 4 --unlock-at 9 > "$dir/l-host.log" &
  h=$!; c=$(code_of "$dir/l-host.log")
  "$cli" view --server $srv --code "$c" --seconds 7 --kind remote --device-key "$phoneKey" --expect-host "$hostDev" --control 50 --keep-control > "$dir/l-held.log" &
  v=$!
  sleep 5.5
  "$cli" view --server $srv --code "$c" --seconds 2.5 --kind remote --device-key "$phoneKey" --expect-host "$hostDev" --control 50 > "$dir/l-asked.log"
  wait $v
  sleep 1.5
  "$cli" view --server $srv --code "$c" --seconds 4 --kind remote --device-key "$phoneKey" --expect-host "$hostDev" --control 100 > "$dir/l-after.log"
  wait $h
  grep -q '"state":"granted"' "$dir/l-held.log" && grep -q '"state":"off","type":"control","why":"locked"' "$dir/l-held.log" && ok "locked: the device that had control loses it (locked)" || bad "locked: $(grep '"type":"control"' "$dir/l-held.log" | head -3)"
  grep -q '"why":"locked"' "$dir/l-asked.log" && ! grep -q '"state":"granted"' "$dir/l-asked.log" && ok "locked: asking for control is refused" || bad "locked, asked: $(grep '"type":"control"' "$dir/l-asked.log" | head -3)"
  grep -q '"state":"granted"' "$dir/l-after.log" && ok "unlocked: control again" || bad "after unlocking: $(grep '"type":"control"' "$dir/l-after.log" | head -3)"
  grep -q '"locked":true,"type":"control-locked"' "$dir/l-host.log" && grep -q '"locked":false,"type":"control-locked"' "$dir/l-host.log" && ok "the sharer is told it is locked and unlocked" || bad "no control-locked events"
}

# 11. a computer that cannot apply input: it can be watched, control is refused
#     with the reason, so the device says why
no_input() {
  "$cli" host --server $srv --password ci --pattern --seconds 6 --kind remote --device-key "$hostKey" --trust-file "$trust" --no-input > "$dir/n-host.log" &
  h=$!; c=$(code_of "$dir/n-host.log")
  "$cli" view --server $srv --code "$c" --seconds 3 --kind remote --device-key "$phoneKey" --expect-host "$hostDev" --control 50 > "$dir/n-view.log"
  wait $h
  grep -q '"why":"unsupported"' "$dir/n-view.log" && ! grep -q '"state":"granted"' "$dir/n-view.log" && grep -q '^RESULT' "$dir/n-view.log" \
    && ok "no input on that computer: control refused as unsupported (watching goes on)" || bad "no input: $(grep '"type":"control"' "$dir/n-view.log" | head -3)"
}

# 12. input not allowed there yet (a Mac whose owner has not given the Accessibility permission): refused with
#     "permission", so the device can say what the owner has to do
not_allowed() {
  "$cli" host --server $srv --password ci --pattern --seconds 6 --kind remote --device-key "$hostKey" --trust-file "$trust" --input-blocked permission > "$dir/p-host.log" &
  h=$!; c=$(code_of "$dir/p-host.log")
  "$cli" view --server $srv --code "$c" --seconds 3 --kind remote --device-key "$phoneKey" --expect-host "$hostDev" --control 50 > "$dir/p-view.log"
  wait $h
  grep -q '"why":"permission"' "$dir/p-view.log" && ! grep -q '"state":"granted"' "$dir/p-view.log" && grep -q '^RESULT' "$dir/p-view.log" \
    && ok "input not allowed there yet: control refused as permission (watching goes on)" || bad "permission: $(grep '"type":"control"' "$dir/p-view.log" | head -3)"
}

# 13. game controllers: a computer with a virtual one gets every state of the device's controller, and it is back
#     to neutral when control ends; a computer with none is not sent any (its keyboard and mouse input still all
#     arrive – an older sharer would take a packet with a controller in it as bad)
controller() {
  "$cli" host --server $srv --password ci --pattern --seconds 7 --kind gaming --device-key "$hostKey" --trust-file "$trust" --pads 1 > "$dir/pad-host.log" &
  h=$!; c=$(code_of "$dir/pad-host.log")
  "$cli" view --server $srv --code "$c" --seconds 5 --kind gaming --device-key "$phoneKey" --expect-host "$hostDev" --control 200 --pad 300 > "$dir/pad-view.log"
  wait $h
  [ "$(json padsAllowed RESULT < "$dir/pad-view.log")" = 1 ] && [ "$(json pads INPUT < "$dir/pad-host.log")" -ge 301 ] && [ "$(json padNeutral INPUT < "$dir/pad-host.log")" = true ] \
    && [ "$(json dx INPUT < "$dir/pad-host.log")" = 200 ] \
    && ok "controller: every state applied ($(json pads INPUT < "$dir/pad-host.log")), neutral again at the end" || bad "controller: $(grep RESULT "$dir/pad-view.log" | grep -o '"pad[A-Za-z]*":[^,]*') / $(grep INPUT "$dir/pad-host.log")"
}

no_controller() {
  "$cli" host --server $srv --password ci --pattern --seconds 7 --kind gaming --device-key "$hostKey" --trust-file "$trust" > "$dir/nopad-host.log" &
  h=$!; c=$(code_of "$dir/nopad-host.log")
  "$cli" view --server $srv --code "$c" --seconds 5 --kind gaming --device-key "$phoneKey" --expect-host "$hostDev" --control 200 --pad 300 > "$dir/nopad-view.log"
  wait $h
  [ "$(json padsAllowed RESULT < "$dir/nopad-view.log")" = 0 ] && [ "$(json pads INPUT < "$dir/nopad-host.log")" = 0 ] && [ "$(json dx INPUT < "$dir/nopad-host.log")" = 200 ] \
    && [ "$(json keyDown INPUT < "$dir/nopad-host.log")" = 1 ] \
    && ok "no controller there: none sent, the keyboard and mouse still all arrive" || bad "no controller: $(grep INPUT "$dir/nopad-host.log")"
}

# 14. a phone's keyboard: text arrives as it was typed, each letter once – over UDP, over the server's WebSocket, and in
#     the next control too (its count starts over); a key held down there repeats here; another screen of the computer, and
#     nothing pressed there while the old picture is still seen
phone_keyboard() {
  text='Árvíztűrő tükörfúrógép – „idézet”, ő és ű, 1+1=2; Привет, 😀👨‍👩‍👧 és még egy kicsit hosszabb szöveg, hogy több darabban menjen.'
  typed() { node -e '
    let s = "";
    for (const l of require("fs").readFileSync(0, "utf8").split("\n").filter((x) => x.startsWith("IN "))) {
      const e = JSON.parse(l.slice(3));
      if (e.text !== undefined) s += e.text;
    }
    process.stdout.write(s);'; }
  "$cli" host --server $srv --password ci --pattern --seconds 13 --kind remote --device-key "$hostKey" --trust-file "$trust" --log-input --key-repeat 300:50 --screens 2 > "$dir/t-host.log" &
  h=$!; c=$(code_of "$dir/t-host.log")
  "$cli" view --server $srv --code "$c" --seconds 3.5 --kind remote --device-key "$phoneKey" --expect-host "$hostDev" --control 1 --type "$text" > "$dir/t-udp.log"
  "$cli" view --server $srv --code "$c" --seconds 3.5 --kind remote --device-key "$phoneKey" --expect-host "$hostDev" --control 1 --tcp --type "$text" > "$dir/t-tcp.log"
  "$cli" view --server $srv --code "$c" --seconds 4 --kind remote --device-key "$phoneKey" --expect-host "$hostDev" --control 1 --hold-key 42:900 --screen 1 > "$dir/t-keys.log"
  wait $h
  [ "$(typed < "$dir/t-host.log")" = "$text$text" ] && ok "text: written there as it was typed, over UDP and over WebSocket, nothing twice" || bad "text: got '$(typed < "$dir/t-host.log")'"
  grep -q '"state":"granted".*"text":true' "$dir/t-udp.log" && ok "text: the device knows that the computer takes it" || bad "text: $(grep granted "$dir/t-udp.log")"
  repeats=$(grep '^IN ' "$dir/t-host.log" | grep '"key":42' | grep -c '"repeat":true')
  [ "$repeats" -ge 8 ] && [ "$repeats" -le 15 ] && [ "$(json keysHeld INPUT < "$dir/t-host.log")" = 0 ] && ok "a key held down for 0.9 s repeats there ($repeats times), and stops with it" || bad "repeats: $repeats"
  grep -q '"screens":2,"state":"granted"' "$dir/t-keys.log" && grep -q '"screen":1,"screens":2,"type":"screens"' "$dir/t-keys.log" && [ "$(grep -c '^SCREEN 1' "$dir/t-host.log")" = 1 ] \
    && ok "another screen: asked for, shown, said" || bad "screens: $(grep -E 'screens' "$dir/t-keys.log" | head -3) / $(grep SCREEN "$dir/t-host.log")"
  if grep '^IN ' "$dir/t-host.log" | grep -q '"button":2,"down":true'; then bad "a click made on the old screen's picture went to the new one"
  elif grep '^IN ' "$dir/t-host.log" | grep -q '"button":3,"down":true'; then ok "a click before the new screen is seen does not go there, one after it does"
  else bad "no click after the screen changed"; fi
}

part watching; part paired_device
done_with
hostDev=$(dev_of "$dir/r-host.log") # (from here on the device is paired)
part refused_pairing; part locked_screen; part no_input; part not_allowed; part controller; part no_controller; part phone_keyboard
done_with

if [ $fail != 0 ]; then
  for f in "$dir"/*.log; do echo "== $f"; grep -v '^EVENT {"type":"view-stats"' "$f" | tail -25; done
fi
exit $fail
