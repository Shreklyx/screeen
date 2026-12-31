#!/usr/bin/env bash
# The account's own computers without pairing, end to end (the server, the native engine – ss-cli): only an approved
# device, only where the owner turned it on, only as long as both hold; what the owner takes back ends at once, also
# with a key held down, and also when the server cannot be asked any more. The computer's state as the other devices see
# it; a temporary invitation's own code; a room given up; an owner who wants to be asked before each control, or does not
# let the screen be seen.
# Usage: [SCREEEN_SERVER_BINARY=…] native/tests/own_devices_session.sh BUILD_DIR [HTTP_PORT] [UDP_PORT]
# (Six parts side by side, each with a server of its own: HTTP_PORT … +20, UDP_PORT … +20.)
set -u
B=${1:-build}
PORT0=${2:-8170}
UDP0=${3:-3570}
cli="$B/ss-cli"
dir=$(mktemp -d); [ -n "${KEEP:-}" ] && echo "logs: $dir"
trap 'kill $(jobs -p) 2>/dev/null; cat "$dir"/*/server.pid 2>/dev/null | xargs kill 2>/dev/null; [ -n "${KEEP:-}" ] || rm -rf "$dir"' EXIT

ok() { echo "ok - $1"; }
bad() { echo "not ok - $1"; }
check() { local what=$1 why=$2; shift 2; if "$@"; then ok "$what"; else bad "$what: $(eval "$why" 2>&1 | head -4 | cut -c1-400)"; fi; }
room_of() { for _ in $(seq 1 80); do grep -q '^ROOM' "$1" 2>/dev/null && break; sleep 0.1; done; grep '^ROOM' "$1" | awk '{print $2}'; }
wait_for() { for _ in $(seq 1 "${3:-80}"); do grep -qF -- "$2" "$1" 2>/dev/null && return 0; sleep 0.1; done; return 1; }
dev_of() { grep '^DEVICE ' "$1" | head -1 | awk '{print $2}'; }
event() { local f=$1 p lines; shift; lines=$(grep '^EVENT' "$f"); for p in "$@"; do lines=$(printf '%s\n' "$lines" | grep -F -- "$p"); done; [ -n "$lines" ]; }
# a number from a RESULT or an INPUT line
num() { local n; n=$(grep "^$2 " "$1" | tail -1 | sed -nE "s/.*\"$3\":(-?[0-9]+).*/\1/p"); echo "${n:--1}"; }
at_least() { [ "$1" -ge "$2" ]; }
events() { echo "grep '^EVENT' '$1' | grep -v stats | tail -4"; }
serve() { # DIR PORT UDP [VAR=…]: a server with its data in DIR
  local d=$1 p=$2 u=$3; shift 3
  mkdir -p "$d/data"
  if [ -n "${SCREEEN_SERVER_BINARY:-}" ]; then
    env HOST=127.0.0.1 PORT="$p" HOST_PASSWORD=ci DIRECT_PORT="$u" DATA_DIR="$d/data" "$@" "$SCREEEN_SERVER_BINARY" >> "$d/server.log" 2>&1 &
  else
    env PORT="$p" HOST_PASSWORD=ci DIRECT_PORT="$u" DATA_DIR="$d/data" "$@" node server/server.js >> "$d/server.log" 2>&1 &
  fi
  echo $! > "$d/server.pid"
  for _ in $(seq 1 60); do curl -fs "http://127.0.0.1:$p/healthz" > /dev/null 2>&1 && return 0; sleep 0.1; done
  echo "not ok - the server did not start: $(tail -2 "$d/server.log")"
}
# the account "anna" with its first computer (approved: it made the account) and a phone (signed in with a password alone)
household() { # DIR SERVER
  "$cli" account --server "$2" --register "anna:jelszo-12345:ci" --device-key "$1/pc.key" --device-name "Irodai gép" --token-file "$1/pc.token" --seconds 1 > "$1/pc-signup.log"
  "$cli" account --server "$2" --login "anna:jelszo-12345" --device-key "$1/phone.key" --device-name "Telefon" --token-file "$1/phone.token" --seconds 1 > "$1/phone-login.log"
}
approve() { "$cli" account --server "$2" --token-file "$1/pc.token" --device-key "$1/pc.key" --device-name "Irodai gép" --approve "$3:jelszo-12345" --seconds 1 > "$1/approve.log"; }

# 1. in without pairing: not before the device is approved; then at once, with the code of the account's list alone;
#    taken off the account with a key held down: out, at once, and the key let go
part1() {
  local d=$dir/1 srv="http://127.0.0.1:$PORT0" pc phone room h p l
  serve "$d" "$PORT0" "$UDP0"; household "$d" "$srv"
  pc=$(dev_of "$d/pc-signup.log"); phone=$(dev_of "$d/phone-login.log")
  check "the device that made the account is an approved one, one with the password alone waits" "grep '^DEVICES' '$d/phone-login.log' | tail -1" \
    sh -c "grep '^DEVICES' '$d/phone-login.log' | tail -1 | grep -F '\"id\":\"$pc\"' | grep -q '\"approved\":true.*\"approved\":false'"
  "$cli" host --server "$srv" --pattern --seconds 24 --kind remote --permanent --always-on --own-devices --log-viewers --device-key "$d/pc.key" --device-name "Irodai gép" \
    --account-token-file "$d/pc.token" --computer "Irodai gép:windows" > "$d/pc.log" & h=$!
  room=$(room_of "$d/pc.log"); room=${room%%.*}
  "$cli" view --server "$srv" --code "$room" --seconds 3 --follow-kind --own-devices --control 200 --device-key "$d/phone.key" --device-name "Telefon" --account-token-file "$d/phone.token" > "$d/waiting.log"
  check "a device that waits for a yes: no picture, no control – and it says why" "$(events "$d/waiting.log")" \
    sh -c "grep -q '\"frames\":0,' '$d/waiting.log' && grep '^EVENT' '$d/waiting.log' | grep -qF 'jóváhagyásra vár' && ! grep -q '^STREAMING on' '$d/pc.log'"
  approve "$d" "$srv" "$phone"
  check "the yes: its answer says which request it is about" "$(events "$d/approve.log")" event "$d/approve.log" '"type":"account"' '"to":"device-approve"'
  "$cli" account --server "$srv" --token-file "$d/pc.token" --device-key "$d/pc.key" --device-name "Irodai gép" --seconds 13 > "$d/list.log" & l=$!
  "$cli" view --server "$srv" --code "$room" --seconds 5 --follow-kind --own-devices --control 300 --device-key "$d/phone.key" --device-name "Telefon" --account-token-file "$d/phone.token" --verify-pattern > "$d/phone.log"
  check "approved: picture and control without link, code or pairing" "$(events "$d/phone.log"); tail -1 '$d/phone.log'" \
    sh -c "[ $(num "$d/phone.log" RESULT frames) -gt 60 ] && grep '^EVENT' '$d/phone.log' | grep '\"type\":\"control\"' | grep -q granted && ! grep -q '\"type\":\"pair' '$d/phone.log'"
  check "the computer says who came in, and that it was not paired" "$(events "$d/pc.log")" sh -c "grep '^EVENT' '$d/pc.log' | grep '\"type\":\"viewers\"' | grep '\"device\":\"Telefon\"' | grep -q '\"own\":true'"
  # … again, holding a key; the owner takes the phone off the account
  "$cli" view --server "$srv" --code "$room" --seconds 7 --follow-kind --own-devices --control 200 --keep-control --hold-at-end --device-key "$d/phone.key" --device-name "Telefon" --account-token-file "$d/phone.token" > "$d/lost.log" & p=$!
  wait_for "$d/lost.log" '"state":"granted"'; sleep 1.5
  "$cli" account --server "$srv" --token-file "$d/pc.token" --device-key "$d/pc.key" --device-name "Irodai gép" --remove-device "$phone:jelszo-12345" --seconds 1 > "$d/remove.log"
  wait $p
  check "taken off the account while it controls: the picture ends at once" "tail -1 '$d/lost.log'" at_least "$(num "$d/lost.log" RESULT lastGap)" 1500
  check "the others see it: always available, own devices let in, who controls it, and that nobody does any more" "grep '^COMPUTERS' '$d/list.log' | tail -3" \
    sh -c "grep '^COMPUTERS' '$d/list.log' | grep '\"always\":true' | grep '\"own\":true' | grep -q '\"busy\":\"Telefon\"' && grep '^COMPUTERS' '$d/list.log' | tail -1 | grep -q '\"busy\":\"\"'"
  "$cli" account --server "$srv" --token-file "$d/phone.token" --device-key "$d/phone.key" --seconds 1 > "$d/phone-back.log"
  check "its kept sign-in is no good any more" "$(events "$d/phone-back.log")" sh -c "grep -q '^ACCOUNT - expired' '$d/phone-back.log' && [ ! -s '$d/phone.token' ]"
  "$cli" account --server "$srv" --login "anna:jelszo-12345" --device-key "$d/phone.key" --device-name "Telefon" --token-file "$d/phone.token" --seconds 1 > /dev/null
  "$cli" view --server "$srv" --code "$room" --seconds 3 --follow-kind --own-devices --control 200 --device-key "$d/phone.key" --account-token-file "$d/phone.token" > "$d/again.log"
  check "signed in again with the password: it waits again, and does not get in" "$(events "$d/again.log")" grep -q '"frames":0,' "$d/again.log"
  kill -INT $h; wait $h; kill $l 2>/dev/null
  check "no key is left held down at the computer" "grep '^INPUT' '$d/pc.log'" sh -c "[ $(num "$d/pc.log" INPUT keyDown) = $(num "$d/pc.log" INPUT keyUp) ] && [ $(num "$d/pc.log" INPUT keysHeld) = 0 ] && [ $(num "$d/pc.log" INPUT keyDown) -ge 3 ]"
}

# 2. the owner's own switches at the computer: only watching; then no unpaired device any more – a paired one stays, until
#    its pairing is taken back
part2() {
  local d=$dir/2 port=$((PORT0 + 4)) srv phone room h p q
  srv="http://127.0.0.1:$port"
  serve "$d" "$port" $((UDP0 + 4)); household "$d" "$srv"; phone=$(dev_of "$d/phone-login.log"); approve "$d" "$srv" "$phone"
  "$cli" account --server "$srv" --login "anna:jelszo-12345" --device-key "$d/tablet.key" --device-name "Tablet" --token-file "$d/tablet.token" --seconds 1 > "$d/tablet-login.log"
  echo "$(dev_of "$d/tablet-login.log") Tablet" > "$d/pc.trust" # (paired with the computer; never approved in the account)
  "$cli" host --server "$srv" --pattern --seconds 18 --kind remote --own-devices --watch-only-at 5 --own-off-at 10 --unpair-at 13 --device-key "$d/pc.key" --device-name "Irodai gép" --trust-file "$d/pc.trust" \
    --account-token-file "$d/pc.token" --computer "Irodai gép:windows" > "$d/pc.log" & h=$!
  room=$(room_of "$d/pc.log")
  dev_of "$d/pc.log" | sed 's/$/ Irodai gép/' > "$d/tablet.trust"
  "$cli" view --server "$srv" --code "$room" --seconds 15 --follow-kind --trust-file "$d/tablet.trust" --device-key "$d/tablet.key" --device-name "Tablet" --account-token-file "$d/tablet.token" > "$d/tablet.log" & q=$!
  "$cli" view --server "$srv" --code "${room%%.*}" --seconds 12 --follow-kind --own-devices --control 200 --keep-control --hold-at-end --device-key "$d/phone.key" --device-name "Telefon" --account-token-file "$d/phone.token" > "$d/phone.log" & p=$!
  wait_for "$d/pc.log" WATCH-ONLY 100
  sleep 1
  check "\"only watching\" at the computer: control ends at once, and says why" "$(events "$d/phone.log")" sh -c "grep '^EVENT' '$d/phone.log' | grep '\"type\":\"control\"' | tail -1 | grep -q disabled"
  "$cli" view --server "$srv" --code "${room%%.*}" --seconds 2 --follow-kind --own-devices --control 200 --device-key "$d/phone.key" --device-name "Telefon" --account-token-file "$d/phone.token" > "$d/ask.log"
  check "asked for again: refused, the picture stays" "$(events "$d/ask.log")" sh -c "grep '^EVENT' '$d/ask.log' | grep '\"type\":\"control\"' | grep -q disabled && [ $(num "$d/ask.log" RESULT frames) -gt 20 ]"
  wait $p $q
  check "own devices turned off at the computer: the unpaired one goes at once" "tail -1 '$d/phone.log'" at_least "$(num "$d/phone.log" RESULT lastGap)" 700
  check "the paired one (never approved in the account) watches on" "tail -1 '$d/tablet.log'" sh -c "[ $(num "$d/tablet.log" RESULT frames) -gt 540 ] && [ $(num "$d/tablet.log" RESULT maxGap) -lt 400 ]"
  check "… until its pairing is taken back: out at once, too" "$(events "$d/tablet.log"); tail -1 '$d/tablet.log'" \
    sh -c "[ $(num "$d/tablet.log" RESULT lastGap) -ge 700 ] && [ $(num "$d/tablet.log" RESULT frames) -lt 840 ] && grep '^EVENT' '$d/tablet.log' | grep -q '\"unpaired\":true'"
  wait $h
  check "no key is left held down" "grep '^INPUT' '$d/pc.log'" test "$(num "$d/pc.log" INPUT keysHeld)" = 0
}

# 3. the server goes: its last word counts for a while (here 3 s) – then who came in on it leaves, a paired one stays.
#    A server that only stops answering is noticed too, and connected to again when it is back
part3() {
  local d=$dir/3 port=$((PORT0 + 8)) srv phone room h p q
  srv="http://127.0.0.1:$port"
  serve "$d" "$port" $((UDP0 + 8)); household "$d" "$srv"; phone=$(dev_of "$d/phone-login.log"); approve "$d" "$srv" "$phone"
  "$cli" account --server "$srv" --login "anna:jelszo-12345" --device-key "$d/tablet.key" --device-name "Tablet" --token-file "$d/tablet.token" --seconds 1 > "$d/tablet-login.log"
  echo "$(dev_of "$d/tablet-login.log") Tablet" > "$d/pc.trust"
  "$cli" host --server "$srv" --pattern --seconds 19 --kind remote --permanent --own-devices --own-grace-ms 3000 --quiet-ms 700 --device-key "$d/pc.key" --device-name "Irodai gép" --trust-file "$d/pc.trust" \
    --account-token-file "$d/pc.token" --computer "Irodai gép:windows" > "$d/pc.log" & h=$!
  room=$(room_of "$d/pc.log")
  dev_of "$d/pc.log" | sed 's/$/ Irodai gép/' > "$d/tablet.trust"
  # a server that does not answer (stopped, its connections open)
  kill -STOP "$(cat "$d/server.pid")"; sleep 3.2; kill -CONT "$(cat "$d/server.pid")"
  sleep 1.5
  check "a server that says nothing is noticed, and connected to again" "$(events "$d/pc.log")" sh -c "[ \$(grep -c '\"type\":\"hosted\"' '$d/pc.log') -ge 2 ]"
  "$cli" view --server "$srv" --code "$room" --seconds 9 --no-relay --follow-kind --trust-file "$d/tablet.trust" --device-key "$d/tablet.key" --device-name "Tablet" --account-token-file "$d/tablet.token" > "$d/tablet.log" & q=$!
  "$cli" view --server "$srv" --code "${room%%.*}" --seconds 9 --no-relay --follow-kind --own-devices --control 200 --keep-control --hold-at-end --device-key "$d/phone.key" --device-name "Telefon" --account-token-file "$d/phone.token" > "$d/phone.log" & p=$!
  wait_for "$d/phone.log" '"state":"granted"'; sleep 1
  kill -9 "$(cat "$d/server.pid")"
  wait $p $q
  check "without the server its last word counts for a while: then the unpaired device is out" "tail -1 '$d/phone.log'" sh -c "[ $(num "$d/phone.log" RESULT frames) -gt 150 ] && [ $(num "$d/phone.log" RESULT lastGap) -gt 900 ]"
  check "a paired one watches on without the server" "tail -1 '$d/tablet.log'" test "$(num "$d/tablet.log" RESULT lastGap)" -lt 400
  wait $h
  check "no key is left held down" "grep '^INPUT' '$d/pc.log'" test "$(num "$d/pc.log" INPUT keysHeld)" = 0
}

# 4. watching rooms: a temporary invitation's own code – alone, without account and link; the account gives a room up
part4() {
  local d=$dir/4 port=$((PORT0 + 12)) srv room code h p pass
  srv="http://127.0.0.1:$port"
  serve "$d" "$port" $((UDP0 + 12)) REQUIRE_ACCOUNT=1; household "$d" "$srv"
  "$cli" host --server "$srv" --pattern --seconds 12 --kind screen --permanent --invite 600:1:1::short --device-key "$d/pc.key" --device-name "Irodai gép" --account-token-file "$d/pc.token" > "$d/pc.log" & h=$!
  room=$(room_of "$d/pc.log"); code=${room%%.*}
  wait_for "$d/pc.log" "PASS "; pass=$(grep '^PASS' "$d/pc.log" | awk '{print $2}')
  check "the invitation has a code of its own: ten letters, not the room's" "grep -E '^(PASS|INVITE)' '$d/pc.log'" sh -c "[ ${#pass} = 10 ] && [ '${pass#"$code"}' = '$pass' ]"
  "$cli" view --server "$srv" --code "$pass" --seconds 6 --verify-pattern > "$d/guest.log" & p=$!
  wait_for "$d/guest.log" '"type":"joined"'; sleep 0.5
  "$cli" view --server "$srv" --code "$pass" --seconds 2 > "$d/second.log"
  "$cli" view --server "$srv" --code "abcdefghjk" --seconds 2 > "$d/wrong.log"
  check "used up: nobody else gets in with it" "$(events "$d/second.log")" event "$d/second.log" '"type":"join-error"' '"code":"invite"'
  check "a wrong one: refused, and it says so" "$(events "$d/wrong.log")" event "$d/wrong.log" 'Ez az ideiglenes kód nem jó'
  "$cli" account --server "$srv" --token-file "$d/pc.token" --device-key "$d/pc.key" --delete-room "$code" --seconds 1 > "$d/delete.log"
  wait $p
  check "with it, and no account: the picture (every pixel right), as a guest" "$(events "$d/guest.log"); tail -1 '$d/guest.log'" \
    sh -c "[ $(num "$d/guest.log" RESULT frames) -gt 60 ] && [ $(num "$d/guest.log" RESULT pixelErrors) = 0 ] && grep '^EVENT' '$d/guest.log' | grep '\"type\":\"joined\"' | grep -q '\"guest\":true'"
  check "the room given up by its account: the sharing and the watching end, each says why" "$(events "$d/pc.log")" \
    sh -c "grep '^EVENT' '$d/pc.log' | grep '\"type\":\"closed\"' | grep -q deleted && grep '^EVENT' '$d/guest.log' | grep '\"type\":\"closed\"' | grep -q deleted && grep '^EVENT' '$d/delete.log' | grep -q '\"type\":\"room-deleted\"'"
  "$cli" view --server "$srv" --code "$room" --seconds 1 --account-token-file "$d/pc.token" > "$d/after.log"
  check "its code opens nothing any more" "$(events "$d/after.log")" event "$d/after.log" '"type":"join-error"' '"code":"notfound"'
  check "no invitation's code in the server's log" "tail -3 '$d/server.log'" sh -c "! grep -qF '$pass' '$d/server.log'"
  kill -INT $h 2>/dev/null; wait $h
}

# 5. the owner wants to be asked: which device it is (its own name, not the one its user writes), a yes, a no – and a
#    question nobody needs an answer to any more is taken back
part5() {
  local d=$dir/5 port=$((PORT0 + 16)) srv phone room h n
  srv="http://127.0.0.1:$port"
  serve "$d" "$port" $((UDP0 + 16)); household "$d" "$srv"; phone=$(dev_of "$d/phone-login.log"); approve "$d" "$srv" "$phone"
  "$cli" host --server "$srv" --pattern --seconds 16 --kind remote --own-devices --ask-control yes,no,- --device-key "$d/pc.key" --device-name "Irodai gép" \
    --account-token-file "$d/pc.token" --computer "Irodai gép:windows" > "$d/pc.log" & h=$!
  room=$(room_of "$d/pc.log"); room=${room%%.*}
  for n in yes no gone; do
    "$cli" view --server "$srv" --code "$room" --seconds 2.5 --follow-kind --own-devices --control 200 --name "Becenév" --device-key "$d/phone.key" --device-name "Telefon" --account-token-file "$d/phone.token" > "$d/$n.log"
  done
  check "asked each time, with the device's own name" "$(events "$d/pc.log")" sh -c "[ \$(grep '^EVENT' '$d/pc.log' | grep '\"type\":\"control-request\"' | grep -c '\"device\":\"Telefon\"') = 3 ]"
  check "a yes: it controls, and the owner sees which device" "$(events "$d/yes.log")" \
    sh -c "grep '^EVENT' '$d/yes.log' | grep '\"type\":\"control\"' | grep -q granted && grep '^EVENT' '$d/pc.log' | grep '\"type\":\"control\"' | grep '\"on\":true' | grep -q '\"device\":\"Telefon\"'"
  check "a no: it does not, the picture stays" "$(events "$d/no.log")" sh -c "grep '^EVENT' '$d/no.log' | grep '\"type\":\"control\"' | tail -1 | grep -q denied && [ $(num "$d/no.log" RESULT frames) -gt 30 ]"
  sleep 0.5
  check "gone without an answer: the question is taken back, that one only" "$(events "$d/pc.log")" sh -c "
    last=\$(grep '^EVENT' '$d/pc.log' | grep '\"type\":\"control-request\"' | tail -1 | sed -E 's/.*\"prompt\":\"([0-9a-f]+)\".*/\1/')
    [ \$(grep -c '\"type\":\"control-closed\"' '$d/pc.log') = 1 ] && grep '\"type\":\"control-closed\"' '$d/pc.log' | grep -q \"\$last\""
  kill -INT $h; wait $h
}

# 6. the screen is not to be seen: neither picture nor sound goes, nobody controls what is not seen, and it is said why;
#    let be seen again, all of it is back
part6() {
  local d=$dir/6 port=$((PORT0 + 20)) srv phone room h p gap
  srv="http://127.0.0.1:$port"
  serve "$d" "$port" $((UDP0 + 20)); household "$d" "$srv"; phone=$(dev_of "$d/phone-login.log"); approve "$d" "$srv" "$phone"
  "$cli" host --server "$srv" --pattern --tone --seconds 16 --kind remote --own-devices --view-off-at 5 --view-on-at 10 --device-key "$d/pc.key" --device-name "Irodai gép" \
    --account-token-file "$d/pc.token" --computer "Irodai gép:windows" > "$d/pc.log" & h=$!
  room=$(room_of "$d/pc.log"); room=${room%%.*}
  watch() { "$cli" view --server "$srv" --code "$room" --follow-kind --own-devices --control 200 --device-key "$d/phone.key" --device-name "Telefon" --account-token-file "$d/phone.token" --seconds "$@"; }
  watch 12 --keep-control --hold-at-end > "$d/phone.log" & p=$!
  wait_for "$d/pc.log" VIEW-OFF 100
  sleep 1
  check "the screen is not to be seen: control ends at once, and it is said why" "$(events "$d/phone.log")" \
    sh -c "grep '^EVENT' '$d/phone.log' | grep '\"type\":\"control\"' | tail -1 | grep -q '\"view\"' && grep '^EVENT' '$d/phone.log' | grep '\"type\":\"view-state\"' | tail -1 | grep -q 'nem engedi a képernyő nézését'"
  watch 2 > "$d/late.log"
  check "… who comes now gets no picture and no sound, is told the same, and cannot control" "$(events "$d/late.log"); tail -1 '$d/late.log'" \
    sh -c "[ $(num "$d/late.log" RESULT frames) = 0 ] && [ $(num "$d/late.log" RESULT audio) = 0 ] && grep '^EVENT' '$d/late.log' | grep -q 'nem engedi a képernyő nézését' && grep '^EVENT' '$d/late.log' | grep '\"type\":\"control\"' | grep -q '\"view\"'"
  wait $p
  gap=$(num "$d/phone.log" RESULT maxGap)
  check "… nothing was sent meanwhile, and it goes on by itself when it may be seen again" "tail -1 '$d/phone.log'" sh -c "[ $gap -ge 4500 ] && [ $gap -lt 7000 ] && [ $(num "$d/phone.log" RESULT lastGap) -lt 500 ]"
  check "… nor was anything captured or encoded then" "grep '^STREAMING' '$d/pc.log'" sh -c "[ \$(grep -c '^STREAMING on' '$d/pc.log') = 2 ]"
  wait $h
  check "… no key is left held down" "grep '^INPUT' '$d/pc.log'" test "$(num "$d/pc.log" INPUT keysHeld)" = 0
}

mkdir -p "$dir"/{1,2,3,4,5,6}
for n in 1 2 3 4 5 6; do part$n > "$dir/$n/result" 2> "$dir/$n/errors" & running[n]=$!; done
wait "${running[@]}"
cat "$dir"/{1,2,3,4,5,6}/result
grep -hv "Killed\|Terminated\|Interrupt" "$dir"/{1,2,3,4,5,6}/errors >&2
[ "$(cat "$dir"/{1,2,3,4,5,6}/result | grep -c '^ok')" -ge 34 ] && ! grep -q '^not ok' "$dir"/{1,2,3,4,5,6}/result
