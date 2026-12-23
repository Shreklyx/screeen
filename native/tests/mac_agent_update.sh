#!/bin/bash
# The always-available agent across an update of the app, for real: the app installed, its login item on, a new version
# put in its place the way the app does it (sign_local.sh), then started. macOS ties the login item to the very program
# that registered it (there is no Apple team in the signature): launchd kills the new version's agent as it starts
# ("Launch Constraint Violation") until the app registers it again – which the new version has to do by itself.
#   mac_agent_update.sh <Screen Share.app>
# For a machine that is thrown away (GitHub's): it installs the app and turns its login item on.
set -u
[ "${GITHUB_ACTIONS:-}" = true ] || { echo "only on GitHub's machines: it installs the app and turns its login item on"; exit 2; }
src=$1
app="/Applications/Screen Share.app"
bin="$app/Contents/MacOS/Screen Share"
job="gui/$UID/hu.mozizas.screenshare.agent"
W=$(mktemp -d) || exit 1

hash_of() { codesign -dvvv "$1" 2>&1 | sed -n 's/^CDHash=//p'; }
agent() { pgrep -f "^Screen Share --agent" | head -1; }
state() {
  launchctl print "$job" 2>&1 | grep -aE '^[[:space:]](state|runs|pid|last exit code|last terminating signal|last exit reason) =' | sed 's/^[[:space:]]*//' | paste -sd, -
  launchctl list | awk -v l="${job##*/}" '$3 == l { print "  (pid " $1 ", status " $2 ")" }'
}
fail() {
  echo "::error::$1"
  echo "launchd: $(state)"
  tail -20 "$HOME/Library/Logs/Screen Share.log" 2>/dev/null
  log show --last 3m --style compact --predicate 'process == "Screen Share" AND eventMessage CONTAINS "agent:"' 2>/dev/null | tail -5
  exit 1
}
runs() { # <version's hash> <seconds>: the agent runs, and it is that version
  local p
  for ((i = 0; i < $2 * 4; i++)); do
    p=$(agent)
    [ -n "$p" ] && [ "$(hash_of "$p")" = "$1" ] && { echo "the agent runs (pid $p) after $((i / 4)) s | $(state)"; return 0; }
    sleep 0.25
  done
  return 1
}

shown() { osascript -l JavaScript -e 'ObjC.import("Foundation"); $.NSFileManager.defaultManager.displayNameAtPath("/Applications/Screen Share.app").js'; }

for v in first second third; do # three builds: three code hashes
  mkdir "$W/$v" && ditto "$src" "$W/$v/Screen Share.app" && echo "$v" >"$W/$v/Screen Share.app/Contents/Resources/build.txt"
  if [ "$v" = first ]; then # the name of the versions before Zeylu
    c="$W/$v/Screen Share.app/Contents"
    rm -r "$c/Resources/hu.lproj" && plutil -remove LSHasLocalizedDisplayName "$c/Info.plist" && plutil -replace CFBundleName -string "Screen Share" "$c/Info.plist"
  fi
  codesign --force --deep --sign - "$W/$v/Screen Share.app" 2>/dev/null
done
helper="$W/sign_local.sh"
cp "$src/Contents/Resources/sign_local.sh" "$helper"

echo "== installed, and the login item turned on"
bash "$helper" sign "$W/first/Screen Share.app" >"$W/sign.log" 2>&1 || { cat "$W/sign.log"; fail "not signed"; }
[ -e "$app" ] && fail "the app is already installed here"
mv "$W/first/Screen Share.app" "$app"
first=$(hash_of "$app")
echo "shown as: $(shown)"
"$bin" --login-item on | tee "$W/on.log"
grep -q '^LOGIN-ITEM on' "$W/on.log" || fail "the login item could not be turned on"
runs "$first" 15 || fail "the agent did not start"
"$bin" --login-item renew | tee "$W/same.log" # (the same version: nothing to do)
grep -q '^RENEW not needed' "$W/same.log" || fail "registered again without an update"

echo "== updated, as the app does it; then the earlier version's agent ends"
bash "$helper" swap 999999 "$app" "$W/second/Screen Share.app" 0 || fail "the update did not go in"
second=$(hash_of "$app")
[ "$first" != "$second" ] || fail "both versions have the same code hash"
kill -9 "$(agent)"
if runs "$second" 14; then echo "(this macOS starts the new version's agent as it is)"; else echo "as it was reported: launchd does not start the new version's agent | $(state)"; fi

echo "== the new version is started"
echo "shown as: $(shown), before it"
open "$app"
runs "$second" 20 || fail "after the update the new version's agent does not run"
kill -9 "$(agent)" # a crash: launchd starts it again
sleep 1
runs "$second" 20 || fail "launchd does not start the new version's agent again"
"$bin" --login-item status | tee "$W/status.log"
grep -q '^LOGIN-ITEM on' "$W/status.log" || fail "the login item is not on any more"
echo "shown as: $(shown)"
[ "$(shown)" = Zeylu ] || fail "macOS still shows the earlier version's name"

echo "== the agent quit by its owner (until the next login), then another update: it stays so, and is the new version's then"
for p in $(pgrep -f "^$bin\$"); do kill "$p"; done
osascript -l JavaScript -e "ObjC.import('AppKit'); \$.NSRunningApplication.runningApplicationWithProcessIdentifier($(agent)).terminate" || fail "the agent could not be asked to quit"
sleep 3
[ -z "$(agent)" ] || fail "the agent does not quit"
state
bash "$helper" swap 999999 "$app" "$W/third/Screen Share.app" 1 || fail "the second update did not go in"
third=$(hash_of "$app")
runs "$third" 12 && fail "the update started the agent its owner had quit"
state
launchctl kickstart "$job" # (what the next login does)
runs "$third" 10 || fail "the new version's agent does not start at the next login"

echo "== quit, and turned off"
for p in $(pgrep -f "^$bin\$"); do kill "$p"; done
"$bin" --login-item off | tee "$W/off.log"
grep -q '^LOGIN-ITEM off' "$W/off.log" || fail "the login item could not be turned off"
sleep 2
[ -z "$(agent)" ] || fail "the agent still runs"
mv "$app" "$W/"
echo "ok"
