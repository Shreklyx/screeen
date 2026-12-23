#!/bin/bash
# What macOS does with a login item (an SMAppService agent) when its app is replaced by another build, as an update
# does it. For GitHub's machines (thrown away afterwards): it puts apps in /Applications and registers login items.
set -u
[ "${GITHUB_ACTIONS:-}" = true ] || { echo "only on GitHub's machines"; exit 2; }
cd "$(dirname "$0")" || exit 1
W=$(mktemp -d) || exit 1
sw_vers | tr '\n' ' '
echo
# (whether this machine enforces launch constraints at all: with SIP off it does not)
csrutil status
sysctl security.mac.amfi 2>&1 | tr '\n' ' '
echo
clang -fobjc-arc -O1 -mmacosx-version-min=13.0 -framework AppKit -framework ServiceManagement trial.m -o "$W/trial" || exit 1
helper=../../native/mac/sign_local.sh

make() { # <name> <build> <version> <own|adhoc>: a build of the app, in $W/<name>-<build>/<name>.app
  local a="$W/$1-$2/$1.app" id="local.screeen.trial.$1"
  mkdir -p "$a/Contents/MacOS" "$a/Contents/Library/LaunchAgents" "$a/Contents/Resources"
  cp "$W/trial" "$a/Contents/MacOS/trial"
  echo "$2" >"$a/Contents/Resources/build.txt"
  cat >"$a/Contents/Info.plist" <<P
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>$id</string><key>CFBundleName</key><string>$1</string>
<key>CFBundleExecutable</key><string>trial</string><key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>1.0.$3</string><key>CFBundleVersion</key><string>$3</string>
<key>LSMinimumSystemVersion</key><string>13.0</string><key>LSUIElement</key><true/>
</dict></plist>
P
  cat >"$a/Contents/Library/LaunchAgents/$id.plist" <<P
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>Label</key><string>$id</string><key>BundleProgram</key><string>Contents/MacOS/trial</string>
<key>ProgramArguments</key><array><string>trial-$1</string><string>--agent</string></array>
<key>AssociatedBundleIdentifiers</key><string>$id</string>
<key>RunAtLoad</key><true/><key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>
<key>ThrottleInterval</key><integer>10</integer><key>ProcessType</key><string>Interactive</string>
<key>LimitLoadToSessionType</key><string>Aqua</string>
</dict></plist>
P
  if [ "$4" = own ]; then
    bash "$helper" sign "$a" >"$W/sign.log" 2>&1 || cat "$W/sign.log"
  else
    codesign --force --sign - "$a" 2>/dev/null
  fi
}

alone() { # one at a time: the updater puts its keychain on the user's list for a moment
  while ! mkdir "$W/lock" 2>/dev/null; do sleep 0.05; done
  "$@"
  rmdir "$W/lock"
}

put() { # <name> <build>: the first one just goes there; the next ones as the app's own updater does it
  local app="/Applications/$1.app"
  if [ ! -e "$app" ]; then mv "$W/$1-$2/$1.app" "$app"; else alone bash "$helper" swap 999999 "$app" "$W/$1-$2/$1.app" 0; fi
  echo "$1: build $2 in place ($(codesign -dvvv "$app" 2>&1 | grep -E '^CDHash=' | cut -c1-19))"
}

n=0
ask() { # <name> <what>: the app does it, started the way a person starts it
  n=$((n + 1))
  local out="$W/$1.$n.out"
  open -n -g -W "/Applications/$1.app" --args "$2" "$out"
  echo "$1: $(cat "$out" 2>/dev/null || echo "$2: no answer")"
}

shows() { # <name>: what launchd has, and whether the agent runs
  local p c
  p=$(launchctl print "gui/$UID/local.screeen.trial.$1" 2>&1 | grep -E '^[[:space:]](state|runs|pid|last exit code|last terminating signal|parent bundle version) =|job state' | sed 's/^[[:space:]]*//' | paste -sd, -)
  c=$(pgrep -f "^trial-$1 --agent" | wc -l | tr -d ' ')
  p="$p, launchctl list: $(launchctl list | awk -v l="local.screeen.trial.$1" '$3 == l { print $1 " " $2 }')"
  local h
  h=$(launchctl print "gui/$UID/local.screeen.trial.$1" 2>/dev/null | tr -d '\000' | LC_ALL=C grep -a -A3 '"cdhash"' | LC_ALL=C sed -n 's/.*0 = //p' | head -c 20 | xxd -p | cut -c1-12)
  p="$p, registered for: ${h:--}"
  echo "$1:     agent $([ "$c" = 0 ] && echo "DOES NOT RUN" || echo runs) | ${p:-not in launchd} | $(tail -1 "/tmp/local.screeen.trial.$1.agent" 2>/dev/null)"
}

down() { # <name>: the agent ends as a crash would end it
  pkill -9 -f "^trial-$1 --agent"
  echo "$1: the agent is killed"
}

S1() { put S1 1; ask S1 status; put S1 2; ask S1 on; sleep 4; shows S1; }
S2() { put S2 1; ask S2 on; sleep 4; shows S2; ask S2 off; sleep 2; shows S2; put S2 2; ask S2 on; sleep 4; shows S2; sleep 12; shows S2; ask S2 off; sleep 2; ask S2 on; sleep 4; shows S2; }
S3() { put S3 1; ask S3 on; sleep 4; shows S3; put S3 2; ask S3 status; shows S3; down S3; sleep 14; shows S3; ask S3 on; sleep 12; shows S3; ask S3 again; sleep 5; shows S3; }
S4() { put S4 1; ask S4 on; sleep 4; shows S4; put S4 2; ask S4 offon; sleep 5; shows S4; sleep 12; shows S4; }
S5() { put S5 1; ask S5 on; sleep 4; shows S5; put S5 2; ask S5 again; sleep 5; shows S5; down S5; sleep 14; shows S5; }
S6() { put S6 1; ask S6 on; sleep 4; shows S6; put S6 2; down S6; sleep 14; shows S6; ask S6 again; sleep 5; shows S6; }
S7() { put S7 1; ask S7 on; sleep 4; shows S7; put S7 2; down S7; sleep 14; shows S7; ask S7 again; sleep 5; shows S7; }
S8() { put S8 1; ask S8 on; sleep 4; shows S8; put S8 2; ask S8 status; sleep 35; shows S8; down S8; sleep 14; shows S8; }

S9() { put S9 1; ask S9 on; sleep 4; shows S9; ask S9 off; sleep 2; put S9 2; ask S9 again; sleep 5; shows S9; down S9; sleep 14; shows S9; put S9 3; ask S9 on; sleep 5; shows S9; ask S9 again; sleep 5; shows S9; }

make S9 3 3 own
for s in S1 S2 S3 S4 S5 S8 S9; do
  make $s 1 1 own
  make $s 2 2 own
done
make S6 1 1 own # the same version number, another signature: the app that signs itself
make S6 2 1 own
make S7 1 1 adhoc # as they come from the build
make S7 2 2 adhoc
for s in S1 S2 S3 S4 S5 S6 S7 S8 S9; do $s >"$W/$s.log" 2>&1 & done
wait
titles=("" "never registered, updated, turned on" "on and off, updated, turned on, off and on" "on, updated, crashed; registered over it; again"
  "on, updated, off and on at once" "on, updated, again (waits for the end of the old one); crashed" "on, the same version signed anew, crashed; again"
  "ad hoc: on, updated, crashed; again" "on, updated, left alone; crashed" "on and off, updated, again, crashed; updated, on over it, again")
for i in 1 2 3 4 5 6 7 8 9; do
  echo
  echo "== S$i: ${titles[$i]}"
  cat "$W/S$i.log"
done
echo
echo "== crash reports"
ls ~/Library/Logs/DiagnosticReports 2>/dev/null | grep -i trial | head -20
for f in ~/Library/Logs/DiagnosticReports/trial*.ips; do
  [ -f "$f" ] && grep -E '"indicator"|"procPath"|"coalitionName"' "$f" | tr -s ' ' | paste -sd' ' - | cut -c1-400
done | head -8
