#!/bin/bash
# Apps with a login item, each signed the way the real one signs itself, with Screen Recording and Accessibility (written
# into this machine's TCC database, tied to their signature as macOS itself does it). What launchd starts differs: the app
# itself, or a starter that becomes it – where it is, and who signed it. Does the agent have the app's permissions?
# For GitHub's machines (thrown away afterwards).
set -u
[ "${GITHUB_ACTIONS:-}" = true ] || { echo "only on GitHub's machines"; exit 2; }
cd "$(dirname "$0")" || exit 1
W=$(mktemp -d) || exit 1
sw_vers | tr '\n' ' '; echo
clang -fobjc-arc -O1 -mmacosx-version-min=13.0 -framework AppKit -framework ServiceManagement -framework ScreenCaptureKit perm.m -o "$W/perm" || exit 1
helper=../../native/mac/sign_local.sh
db="/Library/Application Support/com.apple.TCC/TCC.db"

make() { # <name> <the program launchd starts, in the app> <deep: signed with the app | own: the starter keeps its own signature>
  local a="/Applications/$1.app" id="local.screeen.perm.$1" z
  mkdir -p "$a/Contents/MacOS" "$a/Contents/Library/LaunchAgents" "$a/Contents/Resources"
  cp "$W/perm" "$a/Contents/MacOS/Screen Share" # (the name the starter goes on to)
  z="$a/Contents/$2"
  [ -e "$z" ] || clang -Os -arch arm64 -mmacosx-version-min=13.0 -DFOR="\"$1\"" starter.c -o "$z" || return 1
  codesign --force --sign - --identifier hu.mozizas.screenshare.always "$z" 2>/dev/null
  cat >"$a/Contents/Info.plist" <<P
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>$id</string><key>CFBundleName</key><string>$1</string>
<key>CFBundleExecutable</key><string>Screen Share</string><key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>1.0</string><key>CFBundleVersion</key><string>1</string>
<key>LSMinimumSystemVersion</key><string>13.0</string><key>LSUIElement</key><true/>
</dict></plist>
P
  cat >"$a/Contents/Library/LaunchAgents/$id.plist" <<P
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>Label</key><string>$id</string><key>BundleProgram</key><string>Contents/$2</string>
<key>ProgramArguments</key><array><string>perm-$1</string><string>--agent</string></array>
<key>AssociatedBundleIdentifiers</key><string>$id</string>
<key>RunAtLoad</key><true/><key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>
<key>ThrottleInterval</key><integer>3</integer><key>ProcessType</key><string>Interactive</string>
<key>LimitLoadToSessionType</key><string>Aqua</string>
</dict></plist>
P
  if [ "$3" = own ]; then sed 's/codesign --force --deep/codesign --force/' "$helper" >"$W/sign.sh"; else cp "$helper" "$W/sign.sh"; fi
  bash "$W/sign.sh" sign "$a" >"$W/sign.log" 2>&1 || cat "$W/sign.log"
  echo "$1: $2, $(codesign -dvv "$z" 2>&1 | grep -E '^(Authority|Signature|Identifier)=' | paste -sd' ' -)"
}

allow() { # <name>: Screen Recording and Accessibility, for the app's signature
  local a="/Applications/$1.app" id="local.screeen.perm.$1" req hex s
  req=$(codesign -d -r- "$a" 2>&1 | sed -n 's/^designated => //p')
  csreq -r="$req" -b "$W/$1.req" || return 1
  hex=$(xxd -p "$W/$1.req" | tr -d '\n')
  for s in ScreenCapture Accessibility; do
    sudo sqlite3 "$db" "INSERT OR REPLACE INTO access (service, client, client_type, auth_value, auth_reason, auth_version, csreq, indirect_object_identifier_type, indirect_object_identifier, flags) VALUES ('kTCCService$s', '$id', 0, 2, 4, 1, X'$hex', 0, 'UNUSED', 0);" || return 1
  done
}

make direct "MacOS/Screen Share" deep
make macdeep MacOS/Zeylu deep
make macown MacOS/Zeylu own
make resown Resources/Zeylu own
make resown2 Resources/Zeylu own
all="direct macdeep macown resown resown2"
for n in $all; do allow $n || exit 1; done
sudo pkill -x tccd
sleep 2
for n in $all; do
  open -n -g -W "/Applications/$n.app" --args ask "$W/$n.out"
  open -n -g -W "/Applications/$n.app" --args on "$W/$n.out"
done
sleep 9
for n in $all; do # (started once more, as after a crash or at the next login)
  echo "-- again" >>"/tmp/local.screeen.perm.$n.agent"
  launchctl kickstart -k "gui/$UID/local.screeen.perm.$n"
done
sleep 9
for n in $all; do
  echo "== $n"
  cat "$W/$n.out" "/tmp/local.screeen.perm.$n.agent"
  p=$(pgrep -f "^perm-$n --agent" | head -1)
  echo "       the running program: $(codesign -dvv "$p" 2>&1 | grep -E '^(Identifier|Authority)=' | paste -sd' ' -)"
done
echo "== what tccd says of the agents and Accessibility"
log show --last 90s --info --debug --style compact --predicate 'process == "tccd"' 2>/dev/null | grep -E "Accessibility|PostEvent" | grep -E "perm\.(resown|macown|macdeep)|AUTHREQ" | cut -c1-420 | tail -60
true
