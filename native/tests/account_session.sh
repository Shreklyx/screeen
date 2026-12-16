#!/usr/bin/env bash
# Accounts in the apps, end to end (the server, the native engine – ss-cli): sign up and in, the sign-in kept and
# resumed; a computer that shares is listed online with its room in "Saját gépek" on another device; its control
# room lets in only the account's own devices; a sign-in that is no good any more is forgotten and the room still
# opens; signing out ends the kept sign-in.
# Usage: [SCREEEN_SERVER_BINARY=…] native/tests/account_session.sh BUILD_DIR [HTTP_PORT] [UDP_PORT]
set -u
B=${1:-build}
PORT=${2:-8150}
UDP=${3:-3550}
cli="$B/ss-cli"
srv="http://127.0.0.1:$PORT"
dir=$(mktemp -d); [ -n "${KEEP:-}" ] && echo "logs: $dir"
fail=0
ok() { echo "ok - $1"; }
bad() { echo "not ok - $1"; fail=1; }
room_of() { for i in $(seq 1 60); do grep -q '^ROOM' "$1" 2>/dev/null && break; sleep 0.1; done; grep '^ROOM' "$1" | awk '{print $2}'; }
dev_of() { grep '^DEVICE' "$1" | head -1 | awk '{print $2}'; }
event() { local f=$1 p lines; shift; lines=$(grep '^EVENT' "$f"); for p in "$@"; do lines=$(printf '%s\n' "$lines" | grep -F -- "$p"); done; [ -n "$lines" ]; }

mkdir -p "$dir/data"
if [ -n "${SCREEEN_SERVER_BINARY:-}" ]; then
  HOST=127.0.0.1 PORT=$PORT HOST_PASSWORD=ci DIRECT_PORT=$UDP DATA_DIR="$dir/data" "$SCREEEN_SERVER_BINARY" > "$dir/server.log" 2>&1 &
else
  PORT=$PORT HOST_PASSWORD=ci DIRECT_PORT=$UDP DATA_DIR="$dir/data" node server/server.js > "$dir/server.log" 2>&1 &
fi
server=$!
trap 'kill $server 2>/dev/null; [ -n "${KEEP:-}" ] || rm -rf "$dir"' EXIT
sleep 1.5

# 1. a new account from the app (with the server's sharing password); its sign-in kept
"$cli" account --server $srv --register "anna:jelszo-12345:ci" --token-file "$dir/pc.token" --seconds 2 > "$dir/register.log"
grep -q '^ACCOUNT anna' "$dir/register.log" && [ -s "$dir/pc.token" ] && ! grep -qF -- "$(cat "$dir/pc.token")" "$dir/register.log" \
  && ok "signed up: the sign-in is kept (and not written in the log)" || bad "register: $(grep -E '^ACCOUNT|account-error' "$dir/register.log" | head -3)"
"$cli" account --server $srv --register "anna:masik-jelszo-1:ci" --seconds 2 > "$dir/register2.log"
event "$dir/register2.log" '"type":"account-error"' '"code":"account-exists"' && ok "the same name again: refused" || bad "re-register: $(grep EVENT "$dir/register2.log" | head -2)"
"$cli" account --server $srv --login "anna:rossz-jelszo-1" --seconds 2 > "$dir/wrong.log"
event "$dir/wrong.log" '"type":"account-error"' '"code":"account-auth"' && grep -q '"user":null' "$dir/wrong.log" && ok "a wrong password: not signed in" || bad "wrong pw: $(grep EVENT "$dir/wrong.log" | head -2)"
"$cli" account --server $srv --login "anna:jelszo-12345" --token-file "$dir/phone.token" --seconds 2 > "$dir/phone-login.log"
grep -q '^ACCOUNT anna' "$dir/phone-login.log" && [ -s "$dir/phone.token" ] && ok "signed in on a second device" || bad "login: $(grep EVENT "$dir/phone-login.log" | head -2)"

# 2. the computer shares a control room with its kept sign-in; the phone (its own sign-in) sees it in its list
"$cli" account --server $srv --token-file "$dir/phone.token" --seconds 9 > "$dir/phone-list.log" &
p=$!
sleep 1
"$cli" host --server $srv --password ci --pattern --seconds 30 --kind remote --device-key "$dir/pc.key" --device-name "Irodai gép" \
  --account-token-file "$dir/pc.token" --computer "Irodai gép:windows" > "$dir/pc.log" &
h=$!
room=$(room_of "$dir/pc.log"); pcDev=$(dev_of "$dir/pc.log")
event "$dir/pc.log" '"type":"account"' '"user":"anna"' && [ -n "$room" ] && ok "the computer resumed its sign-in before opening the room" || bad "pc: $(grep EVENT "$dir/pc.log" | head -3)"
wait $p
grep '^COMPUTERS' "$dir/phone-list.log" | grep -F "\"id\":\"$pcDev\"" | grep -F '"online":true' | grep -F "\"room\":\"${room%%.*}\"" | grep -qF '"kind":"remote"' \
  && ok "Saját gépek on the phone: the computer online, with its room" || bad "list: $(grep '^COMPUTERS' "$dir/phone-list.log" | tail -2)"

# 3. its control room: another account's device and a device with no account are refused; the account's own comes in
"$cli" account --server $srv --register "bela:jelszo-67890:ci" --token-file "$dir/bela.token" --seconds 2 > /dev/null
"$cli" view --server $srv --code "$room" --seconds 3 --kind remote --device-key "$dir/bela.key" --account-token-file "$dir/bela.token" > "$dir/bela-view.log"
event "$dir/bela-view.log" '"type":"join-error"' '"code":"owner"' && ok "another account's device: refused" || bad "other account: $(grep EVENT "$dir/bela-view.log" | grep -v stats | head -3)"
"$cli" view --server $srv --code "$room" --seconds 3 --kind remote --device-key "$dir/anon.key" > "$dir/anon-view.log"
event "$dir/anon-view.log" '"type":"join-error"' '"code":"owner"' && ok "a device with no account: refused" || bad "no account: $(grep EVENT "$dir/anon-view.log" | grep -v stats | head -3)"
"$cli" view --server $srv --code "$room" --seconds 3 --kind remote --device-key "$dir/phone.key" --account-token-file "$dir/phone.token" > "$dir/phone-view.log"
event "$dir/phone-view.log" '"type":"joined"' && ! event "$dir/phone-view.log" '"code":"owner"' && ok "the account's own device comes in (control still needs pairing)" || bad "own device: $(grep EVENT "$dir/phone-view.log" | grep -v stats | head -3)"
wait $h

# 4. a kept sign-in that is no good: forgotten, the room still opens (as no account's)
echo "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA" > "$dir/bad.token"
"$cli" host --server $srv --password ci --pattern --seconds 3 --device-key "$dir/pc.key" --account-token-file "$dir/bad.token" --computer "Irodai gép:windows" > "$dir/bad.log"
event "$dir/bad.log" '"type":"account"' '"reason":"expired"' && [ -n "$(room_of "$dir/bad.log")" ] && ok "a bad sign-in: forgotten, the room opens anyway" || bad "bad token: $(grep EVENT "$dir/bad.log" | head -3)"

# 4b. the always-available host: the account's own computer opens its room with no sharing password (its sign-in
#     is the credential); without a good sign-in, no password: refused
"$cli" host --server $srv --pattern --seconds 3 --kind remote --permanent --device-key "$dir/pc.key" --account-token-file "$dir/pc.token" --computer "Irodai gép:windows" > "$dir/nopw.log"
[ -n "$(room_of "$dir/nopw.log")" ] && ! event "$dir/nopw.log" '"type":"host-error"' && ok "the account's computer opens its room without the sharing password" || bad "no password, signed in: $(grep EVENT "$dir/nopw.log" | head -3)"
"$cli" host --server $srv --pattern --seconds 3 --kind remote --device-key "$dir/pc.key" --account-token-file "$dir/bad.token" --computer "Irodai gép:windows" > "$dir/nopw-bad.log"
event "$dir/nopw-bad.log" '"type":"host-error"' '"code":"auth"' && [ -z "$(room_of "$dir/nopw-bad.log")" ] && ok "no password and no good sign-in: refused" || bad "no password, no sign-in: $(grep EVENT "$dir/nopw-bad.log" | head -3)"
"$cli" host --server $srv --pattern --seconds 3 --kind remote --account-token-file "$dir/phone.token" > "$dir/nopw-nocomp.log"
event "$dir/nopw-nocomp.log" '"type":"host-error"' '"code":"auth"' && ok "signed in but not as a computer of the account: the password is still needed" || bad "no computer: $(grep EVENT "$dir/nopw-nocomp.log" | head -3)"

# 5. signing out: the kept sign-in is no good any more; removing a computer from the list
"$cli" account --server $srv --token-file "$dir/phone.token" --remove-computer "$pcDev" --logout --seconds 2 > "$dir/logout.log"
grep '^COMPUTERS' "$dir/logout.log" | tail -1 | grep -q '^COMPUTERS \[\]' && ok "the computer taken off the list" || bad "remove: $(grep '^COMPUTERS' "$dir/logout.log" | tail -1)"
grep -q '^ACCOUNT - $' "$dir/logout.log" && [ ! -s "$dir/phone.token" ] && ok "signed out: the kept sign-in emptied" || bad "logout: $(grep -E '^ACCOUNT' "$dir/logout.log")"
old=$(cat "$dir/pc.token"); cp "$dir/pc.token" "$dir/pc-old.token"
"$cli" account --server $srv --token-file "$dir/pc.token" --logout-all jelszo-12345 --seconds 2 > /dev/null
"$cli" account --server $srv --token-file "$dir/pc-old.token" --seconds 2 > "$dir/after.log"
grep -q '^ACCOUNT - expired' "$dir/after.log" && [ ! -s "$dir/pc-old.token" ] && ok "signed out everywhere: an old sign-in is refused and forgotten" || bad "logout-all: $(grep -E '^ACCOUNT|EVENT' "$dir/after.log" | head -3)"

[ -n "$old" ] && grep -qF -- "$old" "$dir/server.log" && bad "a sign-in token in the server's log" || ok "no sign-in token in the server's log"
exit $fail
