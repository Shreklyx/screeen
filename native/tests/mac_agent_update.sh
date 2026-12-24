#!/bin/bash
# The always-available agent across updates of the app, for real: the app installed, its login item on, a new version put
# in its place the way the app does it (the installed version's sign_local.sh), then started. And the app opened while its
# agent runs, which macOS takes for the app.
# macOS ties a login item to the code hash of the program it starts (there is no Apple team in the signature), keeps the
# first one it saw under the item's name, and kills any other one as it starts ("Launch Constraint Violation"). So that
# program is a small one that never changes and becomes the app's (native/mac/starter). GitHub's Macs do not enforce the
# rule: what is looked at is which hash macOS keeps – and that the agent is always the installed version's.
#   mac_agent_update.sh <Screen Share.app> <the app of 2.2.147, whose login item was the app itself>
# For a machine that is thrown away (GitHub's): it installs the app and turns its login item on.
set -u
[ "${GITHUB_ACTIONS:-}" = true ] || { echo "only on GitHub's machines: it installs the app and turns its login item on"; exit 2; }
src=$1 released=$2
app="/Applications/Screen Share.app"
bin="$app/Contents/MacOS/Screen Share"
item=hu.mozizas.screenshare.always earlier=hu.mozizas.screenshare.agent
W=$(mktemp -d) || exit 1

hash_of() { codesign -dvvv "$1" 2>&1 | sed -n 's/^CDHash=//p'; }
agent() { pgrep -f "^Screen Share --agent" | head -1; }
app_runs() { pgrep -f "^$bin\$"; }
job() { launchctl print "gui/$UID/$1" 2>/dev/null; }
state() {
  local l
  for l in $item $earlier; do
    job $l | grep -aE '^[[:space:]](state|runs|pid|last exit code|last terminating signal|last exit reason) =' | sed 's/^[[:space:]]*//' | paste -sd, - | sed "s/^/${l##*.}: /"
  done
}
fail() {
  echo "::error::$1"
  echo "launchd: $(state)"
  tail -20 "$HOME/Library/Logs/Screen Share.log" 2>/dev/null
  log show --last 3m --style compact --predicate 'process == "Screen Share" AND eventMessage CONTAINS "agent:"' 2>/dev/null | tail -5
  exit 1
}
runs() { # <version's hash> <seconds>: the agent runs, and it is that version
  local p i
  for ((i = 0; i < $2 * 4; i++)); do
    p=$(agent)
    [ -n "$p" ] && [ "$(hash_of "$p")" = "$1" ] && { echo "the agent runs (pid $p) after $((i / 4)) s | $(state)"; return 0; }
    sleep 0.25
  done
  return 1
}
keeps() { # <hash>: the login items' database, a file that only root reads, has it (it is written a little later)
  local i
  for ((i = 0; i < 10; i++)); do
    sudo find /private/var/db/com.apple.backgroundtaskmanagement -type f -name '*.btm' -exec cat {} + 2>/dev/null |
      python3 -c 'import sys; sys.exit(bytes.fromhex(sys.argv[1]) not in sys.stdin.buffer.read())' "$1" && return 0
    sleep 1
  done
  return 1
}
shown() { osascript -l JavaScript -e 'ObjC.import("Foundation"); $.NSFileManager.defaultManager.displayNameAtPath("/Applications/Screen Share.app").js'; }
quit_app() { local p; for p in $(app_runs); do kill "$p"; done; sleep 1; }
comes_up() { # <seconds>: the app itself runs, not only its agent
  local i
  for ((i = 0; i < $1 * 4; i++)); do [ -n "$(app_runs)" ] && return 0; sleep 0.25; done
  return 1
}
policy() { osascript -l JavaScript -e "ObjC.import('AppKit'); \$.NSRunningApplication.runningApplicationWithProcessIdentifier($1).activationPolicy"; } # 0: in the Dock, 1: not
quit_agent() { # as its menu does it
  osascript -l JavaScript -e "ObjC.import('AppKit'); \$.NSRunningApplication.runningApplicationWithProcessIdentifier($(agent)).terminate" || fail "the agent could not be asked to quit"
  sleep 3
  [ -z "$(agent)" ] || fail "the agent does not quit"
}
update() { # <version> <0 | 1: started afterwards> [the installed version's helper]: as the app does it
  bash "${3:-$helper}" swap 999999 "$app" "$W/$1/Screen Share.app" "$2" || fail "the update to the $1 version did not go in"
}
settled() { # put in place by 2.2.147, which signs the agent's starter anew: the new version puts that right as it starts first
  local i
  for ((i = 0; i < 80; i++)); do cmp -s "$app/Contents/MacOS/Zeylu" "$src/Contents/Resources/Zeylu" && [ -n "$(app_runs)" ] && return 0; sleep 0.25; done
  return 1
}

for v in second third fourth fifth; do # this version four times: four code hashes
  mkdir "$W/$v" && ditto "$src" "$W/$v/Screen Share.app" && echo "$v" >"$W/$v/Screen Share.app/Contents/Resources/build.txt"
  codesign --force --sign - "$W/$v/Screen Share.app" 2>/dev/null
done
for v in first again; do mkdir "$W/$v" && ditto "$released" "$W/$v/Screen Share.app"; done
# (the name of the versions before Zeylu, to see that an update brings the new one)
c="$W/first/Screen Share.app/Contents"
rm -r "$c/Resources/hu.lproj" && plutil -remove LSHasLocalizedDisplayName "$c/Info.plist" && plutil -replace CFBundleName -string "Screen Share" "$c/Info.plist"
codesign --force --sign - "$W/first/Screen Share.app" 2>/dev/null
helper="$W/sign_local.sh" helper147="$W/sign_2.2.147.sh"
cp "$src/Contents/Resources/sign_local.sh" "$helper"
cp "$released/Contents/Resources/sign_local.sh" "$helper147"

echo "== 2.2.147 installed, and its login item turned on"
bash "$helper147" sign "$W/first/Screen Share.app" >"$W/sign.log" 2>&1 || { cat "$W/sign.log"; fail "not signed"; }
[ -e "$app" ] && fail "the app is already installed here"
mv "$W/first/Screen Share.app" "$app"
first=$(hash_of "$app")
echo "shown as: $(shown)"
"$bin" --login-item on | tee "$W/on.log"
grep -q '^LOGIN-ITEM on' "$W/on.log" || fail "the login item could not be turned on"
runs "$first" 15 || fail "the agent did not start"
database=yes
keeps "$first" || { database=no; echo "::warning::the login items' database does not say which program it keeps: not looked at"; }

echo "== updated by 2.2.147 and started: the new version's own login item in the earlier one's place"
starter=$(hash_of "$src/Contents/Resources/Zeylu")
[ -n "$starter" ] || fail "the starter has no signature"
update second 1 "$helper147"
cmp -s "$app/Contents/MacOS/Zeylu" "$src/Contents/Resources/Zeylu" || echo "(2.2.147 signed the starter anew)"
if ! comes_up 8; then
  # 2.2.147 starts it with a plain "open": macOS takes the running agent for the app and starts nothing. Nothing in the
  # new version can help that; the way out is that agent's own menu, "Zeylu megnyitása", which does this:
  echo "::notice::macOS took 2.2.147's agent for the app: the update is in place, but was not started"
  open -n "$app"
fi
settled || fail "the new version does not put its agent's starter right"
second=$(hash_of "$app")
[ "$first" != "$second" ] || fail "the versions cannot be told apart"
runs "$second" 25 || fail "after the update the new version's agent does not run"
job $earlier >/dev/null && fail "the earlier version's login item is still there"
[ $database = no ] || keeps "$starter" || fail "macOS does not keep the starter's hash for the login item"
kill -9 "$(agent)" # a crash: launchd starts it again
sleep 1
runs "$second" 20 || fail "launchd does not start the new version's agent again"
"$bin" --login-item status | tee "$W/status.log"
grep -q '^LOGIN-ITEM on' "$W/status.log" || fail "the login item is not on any more"
"$bin" --login-item renew | tee "$W/same.log" # (the same version: nothing to do)
grep -q '^RENEW not needed' "$W/same.log" || fail "renewed without an update"
echo "shown as: $(shown)"
[ "$(shown)" = Zeylu ] || fail "macOS still shows the earlier version's name"

echo "== the app opened while its agent runs: it starts, once, and the agent stays out of the Dock"
quit_app
[ -z "$(app_runs)" ] || fail "the app does not quit"
open "$app"; open "$app" # (as a double click in the Dock)
comes_up 8 || fail "opened while its agent runs, the app does not start"
sleep 3
[ "$(app_runs | wc -l | tr -d ' ')" = 1 ] || fail "opened twice in a moment, the app runs twice"
[ "$(policy "$(agent)")" = 1 ] || fail "the agent is in the Dock now"
open "$app"
sleep 3
[ "$(app_runs | wc -l | tr -d ' ')" = 1 ] || fail "opened once more, the app runs twice"
[ "$(policy "$(agent)")" = 1 ] || fail "the agent is in the Dock now"
front=$(osascript -l JavaScript -e "ObjC.import('AppKit'); \$.NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier")
echo "in front: $([ "$front" = "$(app_runs)" ] && echo "the app" || { [ "$front" = "$(agent)" ] && echo "its agent" || echo "another app"; })"
[ "$front" = "$(agent)" ] && fail "the agent is in front, not the app"

echo "== updated again: the same starter, and the running agent is the new version's as soon as that is started"
quit_app
update third 1
third=$(hash_of "$app")
[ "$second" != "$third" ] || fail "both versions have the same code hash"
cmp "$app/Contents/MacOS/Zeylu" "$src/Contents/Resources/Zeylu" || fail "signing changed the starter: macOS would not start it"
runs "$third" 25 || fail "after the second update the agent is still the earlier version's"

echo "== the agent quit by its owner (until the next login), then another update: it stays so, and is the new version's then"
quit_app
quit_agent
state
update fourth 1
fourth=$(hash_of "$app")
runs "$fourth" 12 && fail "the update started the agent its owner had quit"
state
launchctl kickstart "gui/$UID/$item" # (what the next login does)
runs "$fourth" 10 || fail "the new version's agent does not start at the next login"

echo "== quit, and turned off"
quit_app
"$bin" --login-item off | tee "$W/off.log"
grep -q '^LOGIN-ITEM off' "$W/off.log" || fail "the login item could not be turned off"
sleep 2
[ -z "$(agent)" ] || fail "the agent still runs"

echo "== 2.2.147 once more, its agent quit by its owner, then the update: nothing starts until the next login"
update again 0 "$helper147"
again=$(hash_of "$app")
"$bin" --login-item on | tee "$W/on.log"
runs "$again" 15 || fail "the earlier version's agent did not start"
quit_agent
defaults delete hu.mozizas.screenshare.native signTried # (once per build the app signs itself, and all of these have one build number)
update fifth 1 "$helper147"
comes_up 8 || fail "the update was not started, though no agent runs"
settled || fail "the new version does not put its agent's starter right"
fifth=$(hash_of "$app")
for ((i = 0; i < 80; i++)); do job $item >/dev/null && ! job $earlier >/dev/null && break; sleep 0.25; done
sleep 3
state
job $item >/dev/null || fail "the new version did not take the login item over"
job $earlier >/dev/null && fail "the earlier version's login item is still there"
[ -z "$(agent)" ] || fail "the update started the agent its owner had quit"
launchctl kickstart "gui/$UID/$item"
runs "$fifth" 10 || fail "the new version's agent does not start at the next login"
quit_app
"$bin" --login-item off | tee "$W/off.log"
grep -q '^LOGIN-ITEM off' "$W/off.log" || fail "the login item could not be turned off"
mv "$app" "$W/"
echo "ok"
