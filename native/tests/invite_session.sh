#!/usr/bin/env bash
# Temporary read-only invitations, end to end (the server, a native sharer, native guests – ss-cli): a guest
# comes in with the invitation's link even into a room with a password, watches, and gets no control; a
# single-use invitation lets no one else in; revoking puts its guests out at once; an invitation's own password;
# invite-only puts out those who came in without one; an invitation that lasts until the sharer ends the session;
# a numeric access code.
# Usage: [SCREEEN_SERVER_BINARY=…] native/tests/invite_session.sh BUILD_DIR [HTTP_PORT] [UDP_PORT]
set -u
B=${1:-build}
PORT=${2:-8140}
UDP=${3:-3540}
cli="$B/ss-cli"
srv="http://127.0.0.1:$PORT"
h265=native/tests/data/test.h265
dir=$(mktemp -d); [ -n "${KEEP:-}" ] && echo "logs: $dir"
fail=0
ok() { echo "ok - $1"; }
bad() { echo "not ok - $1"; fail=1; }
check() { node -e "const r=JSON.parse(require('fs').readFileSync('$1','utf8').split('\n').find(l=>l.startsWith('RESULT ')).slice(7)); process.exit(($2)?0:1)" 2>/dev/null; }
result() { grep '^RESULT' "$1" | cut -c1-300; }
code_of() { grep '^INVITE' "$1" | head -1 | awk '{print $4}'; }
invite_of() { for i in $(seq 1 80); do grep -q '^INVITE' "$1" 2>/dev/null && break; sleep 0.1; done; grep '^INVITE' "$1" | head -1 | awk '{print $2}'; }
room_of() { for i in $(seq 1 60); do grep -q '^ROOM' "$1" 2>/dev/null && break; sleep 0.1; done; grep '^ROOM' "$1" | awk '{print $2}'; }
# an event line with all the given parts (the engine writes its keys in alphabetical order)
event() { local f=$1 p lines; shift; lines=$(grep '^EVENT' "$f"); for p in "$@"; do lines=$(printf '%s\n' "$lines" | grep -F -- "$p"); done; [ -n "$lines" ]; }

if [ -n "${SCREEEN_SERVER_BINARY:-}" ]; then
  HOST=127.0.0.1 PORT=$PORT HOST_PASSWORD=ci DIRECT_PORT=$UDP "$SCREEEN_SERVER_BINARY" > "$dir/server.log" 2>&1 &
else
  PORT=$PORT HOST_PASSWORD=ci DIRECT_PORT=$UDP node server/server.js > "$dir/server.log" 2>&1 &
fi
server=$!
trap 'kill $server 2>/dev/null; [ -n "${KEEP:-}" ] || rm -rf "$dir"' EXIT
sleep 1.5

# 1. a room with a password; a single-use invitation for one viewer
"$cli" host --server $srv --password ci --hevc $h265 --access szoba --invite 600:1:1 --seconds 12 --log-viewers > "$dir/a-host.log" &
h=$!; inv=$(invite_of "$dir/a-host.log"); room=$(room_of "$dir/a-host.log")
[ -n "$inv" ] && [ "${inv%%~*}" = "$room" ] && ok "the invitation's link: the room's code and key, and its token" || bad "invite link: '$inv' room '$room'"
"$cli" view --server $srv --code "$inv" --seconds 5 --hevc --control 20 > "$dir/a-guest.log"
check "$dir/a-guest.log" "r.hevcFrames>50 && r.control!=='granted' && r.inputSent===0" && event "$dir/a-guest.log" '"type":"joined"' '"guest":true' \
  && ok "the guest watches without the room's password, and gets no control" || bad "guest: $(result "$dir/a-guest.log")"
grep '^EVENT' "$dir/a-host.log" | grep '"type":"viewers"' | grep -q '"guest":true' && ok "the sharer's list marks the guest" || bad "host list has no guest"
"$cli" view --server $srv --code "$inv" --seconds 2 --hevc > "$dir/a-again.log"
event "$dir/a-again.log" '"type":"join-error"' '"code":"invite"' && ok "single use: no one else comes in with it" || bad "reuse: $(grep '^EVENT' "$dir/a-again.log" | head -3)"
"$cli" view --server $srv --code "$room" --seconds 2 --hevc > "$dir/a-plain.log"
event "$dir/a-plain.log" '"type":"join-error"' '"code":"access"' && ok "the room's link alone still needs its password" || bad "plain: $(grep '^EVENT' "$dir/a-plain.log" | head -3)"
wait $h

# 2. revoking: its guests are put out at once
"$cli" host --server $srv --password ci --hevc $h265 --invite 600:0:2 --revoke-after 5 --seconds 9 > "$dir/r-host.log" &
h=$!; inv=$(invite_of "$dir/r-host.log")
"$cli" view --server $srv --code "$inv" --seconds 7 --hevc > "$dir/r-guest.log"
grep -q '^REVOKED' "$dir/r-host.log" && event "$dir/r-guest.log" '"type":"closed"' '"reason":"revoked"' && check "$dir/r-guest.log" "r.hevcFrames>30" \
  && ok "revoked: the guest was put out" || bad "revoke: $(grep '^EVENT' "$dir/r-guest.log" | grep -v stats | tail -3)"
"$cli" view --server $srv --code "$inv" --seconds 2 --hevc > "$dir/r-again.log"
event "$dir/r-again.log" '"code":"invite"' && ok "a revoked invitation lets no one in" || bad "after revoke: $(grep '^EVENT' "$dir/r-again.log" | head -3)"
wait $h

# 3. an invitation's own password; invite-only puts out those who came in without one
"$cli" host --server $srv --password ci --hevc $h265 --invite 600:0:1:kod --invite-only-after 5 --seconds 10 > "$dir/p-host.log" &
h=$!; inv=$(invite_of "$dir/p-host.log"); room=$(room_of "$dir/p-host.log")
"$cli" view --server $srv --code "$room" --seconds 8 --hevc > "$dir/p-plain.log" &
p=$!
"$cli" view --server $srv --code "$inv" --seconds 2 --hevc > "$dir/p-nopw.log"
event "$dir/p-nopw.log" '"type":"join-error"' '"code":"access"' '"invite":true' && ok "the invitation's password is asked for" || bad "no pw: $(grep '^EVENT' "$dir/p-nopw.log" | head -3)"
"$cli" view --server $srv --code "$inv" --access kod --seconds 6 --hevc > "$dir/p-guest.log"
wait $p
check "$dir/p-guest.log" "r.hevcFrames>50" && ! event "$dir/p-guest.log" '"type":"closed"' && ok "with it the guest watches (and stays when the room becomes invite-only)" || bad "pw guest: $(result "$dir/p-guest.log")"
event "$dir/p-plain.log" '"type":"closed"' '"reason":"invite-only"' && ok "invite-only: the viewer without an invitation is put out" || bad "invite-only: $(grep '^EVENT' "$dir/p-plain.log" | grep -v stats | tail -3)"
wait $h

# 4. until the sharer ends the session: its guest goes when the sharer does (it ends the room: "closed"; a lost
#    sharer: "ended", see test/server.test.js)
"$cli" host --server $srv --password ci --hevc $h265 --invite 0:0:2 --seconds 6 > "$dir/s-host.log" &
h=$!; inv=$(invite_of "$dir/s-host.log")
"$cli" view --server $srv --code "$inv" --seconds 9 --hevc > "$dir/s-guest.log"
wait $h
check "$dir/s-guest.log" "r.hevcFrames>30" && event "$dir/s-guest.log" '"type":"joined"' '"inviteExpires":0' \
  && { event "$dir/s-guest.log" '"type":"closed"' '"reason":"ended"' || event "$dir/s-guest.log" '"type":"closed"' '"reason":"closed"'; } && ok "a session invitation: the guest watches until the sharer ends it" \
  || bad "session: $(grep '^EVENT' "$dir/s-guest.log" | grep -v stats | tail -3)"

# 5. a numeric access code (single use): the wrong one is refused, the right one lets the guest in
"$cli" host --server $srv --password ci --hevc $h265 --invite 900:1:1:# --seconds 8 > "$dir/n-host.log" &
h=$!; inv=$(invite_of "$dir/n-host.log"); num=$(code_of "$dir/n-host.log")
case "$num" in [0-9][0-9][0-9][0-9][0-9][0-9]) ok "the sharer gets a 6-digit access code";; *) bad "numeric code: '$num'";; esac
wrong=000000; [ "$num" = 000000 ] && wrong=000001
"$cli" view --server $srv --code "$inv" --access $wrong --seconds 2 --hevc > "$dir/n-wrong.log"
event "$dir/n-wrong.log" '"type":"join-error"' '"code":"access"' '"invite":true' && ok "a wrong code is refused" || bad "wrong code: $(grep '^EVENT' "$dir/n-wrong.log" | head -3)"
"$cli" view --server $srv --code "$inv" --access "$num" --seconds 4 --hevc > "$dir/n-guest.log"
check "$dir/n-guest.log" "r.hevcFrames>30" && ok "with the code the guest watches" || bad "code guest: $(result "$dir/n-guest.log")"
wait $h

[ $fail = 0 ] && echo "invite sessions: all passed" || echo "invite sessions: FAILED"
exit $fail
