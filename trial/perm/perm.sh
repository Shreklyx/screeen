#!/bin/bash
# Three apps with a login item, each signed the way the real one signs itself. Two have Screen Recording and Accessibility
# (written into this machine's TCC database, tied to their signature as macOS itself does it): one's agent is started by
# launchd directly, the other's through the app's real starter (Zeylu, signed by itself, among the resources), which
# becomes it. The third has no permission: the comparison.
# For GitHub's machines (thrown away afterwards).
set -u
[ "${GITHUB_ACTIONS:-}" = true ] || { echo "only on GitHub's machines"; exit 2; }
cd "$(dirname "$0")" || exit 1
W=$(mktemp -d) || exit 1
sw_vers | tr '\n' ' '; echo
csrutil status
clang -fobjc-arc -O1 -mmacosx-version-min=13.0 -framework AppKit -framework ServiceManagement -framework ScreenCaptureKit perm.m -o "$W/perm" || exit 1
helper=../../native/mac/sign_local.sh
db="/Library/Application Support/com.apple.TCC/TCC.db"

make() { # <name> <the program launchd starts, in the app>
  local a="/Applications/$1.app" id="local.screeen.perm.$1"
  mkdir -p "$a/Contents/MacOS" "$a/Contents/Library/LaunchAgents" "$a/Contents/Resources"
  cp "$W/perm" "$a/Contents/MacOS/Screen Share" # (the name the starter goes on to)
  cp -p Zeylu "$a/Contents/Resources/"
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
<key>ThrottleInterval</key><integer>10</integer><key>ProcessType</key><string>Interactive</string>
<key>LimitLoadToSessionType</key><string>Aqua</string>
</dict></plist>
P
  bash "$helper" sign "$a" >"$W/sign.log" 2>&1 || cat "$W/sign.log"
  cmp Zeylu "$a/Contents/Resources/Zeylu" || echo "signing changed the starter"
}

allow() { # <name>: Screen Recording and Accessibility, for the app's signature
  local a="/Applications/$1.app" id="local.screeen.perm.$1" req hex s
  req=$(codesign -d -r- "$a" 2>&1 | sed -n 's/^designated => //p')
  echo "$1 is: $req"
  csreq -r="$req" -b "$W/$1.req" || return 1
  hex=$(xxd -p "$W/$1.req" | tr -d '\n')
  for s in ScreenCapture Accessibility; do
    sudo sqlite3 "$db" "INSERT OR REPLACE INTO access (service, client, client_type, auth_value, auth_reason, auth_version, csreq, indirect_object_identifier_type, indirect_object_identifier, flags) VALUES ('kTCCService$s', '$id', 0, 2, 4, 1, X'$hex', 0, 'UNUSED', 0);" || return 1
  done
}

make direct "MacOS/Screen Share"
make starter Resources/Zeylu
make nothing Resources/Zeylu
allow direct && allow starter || exit 1
sudo pkill -x tccd
sleep 2
for n in direct starter nothing; do
  open -n -g -W "/Applications/$n.app" --args ask "$W/$n.out"
  open -n -g -W "/Applications/$n.app" --args on "$W/$n.out"
done
sleep 14
for n in direct starter nothing; do
  echo "== $n"
  cat "$W/$n.out" "/tmp/local.screeen.perm.$n.agent"
  p=$(pgrep -f "^perm-$n --agent" | head -1)
  echo "       the running program: $(ps -o comm= -p "${p:-0}" 2>/dev/null)"
  sudo sqlite3 "$db" "SELECT service, client, auth_value FROM access WHERE client = 'local.screeen.perm.$n';"
done
