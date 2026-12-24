#!/bin/bash
# After an update macOS refused the login item (an SMAppService agent) of 2.2.147 although the app had taken it off and
# registered it again: "Launch Constraint Violation", on a Mac that enforces launch constraints. What helps? GitHub's
# Macs do not enforce them and cannot be told to, so everything starts there: what tells the ways apart is which code
# hash macOS keeps for the login item (its database is a file that only root reads).
# For GitHub's machines (thrown away afterwards): it puts apps in /Applications and registers login items.
set -u
[ "${GITHUB_ACTIONS:-}" = true ] || { echo "only on GitHub's machines"; exit 2; }
cd "$(dirname "$0")" || exit 1
W=$(mktemp -d) || exit 1
T0=$(date '+%Y-%m-%d %H:%M:%S')
sw_vers | tr '\n' ' '
echo
csrutil status
echo "== launch constraints: enforced here?"
sysctl security.mac.amfi 2>&1 | grep launch
clang -fobjc-arc -O1 -mmacosx-version-min=13.0 -framework AppKit -framework ServiceManagement trial.m -o "$W/trial" || exit 1
for s in A7 A8 A9; do clang -O1 -mmacosx-version-min=13.0 -DFOR="\"$s\"" start.c -o "$W/start-$s" || exit 1; done
helper=../../native/mac/sign_local.sh

plist() { # <app> <label> <program> <name> <comment>
  cat >"$1/Contents/Library/LaunchAgents/$2.plist" <<P
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<!-- $5 -->
<plist version="1.0"><dict>
<key>Label</key><string>$2</string><key>BundleProgram</key><string>Contents/MacOS/$3</string>
<key>ProgramArguments</key><array><string>trial-$4</string><string>--agent</string></array>
<key>AssociatedBundleIdentifiers</key><string>local.screeen.trial.$4</string>
<key>RunAtLoad</key><true/><key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>
<key>ThrottleInterval</key><integer>10</integer><key>ProcessType</key><string>Interactive</string>
<key>LimitLoadToSessionType</key><string>Aqua</string>
</dict></plist>
P
}

make() { # <name> <build> <same|own: the plist in each build> <trial|start: the program launchd starts> [<name of a plist>[:<program>] ...]
  local name=$1 build=$2 text="the same in every build" program=$4 a="$W/$1-$2/$1.app" id="local.screeen.trial.$1" p
  [ "$3" = own ] && text="build $2"
  shift 4
  mkdir -p "$a/Contents/MacOS" "$a/Contents/Library/LaunchAgents" "$a/Contents/Resources"
  cp "$W/trial" "$a/Contents/MacOS/trial"
  case "$program $*" in *start*) cp "$W/start-$name" "$a/Contents/MacOS/start" ;; esac
  echo "$build" >"$a/Contents/Resources/build.txt"
  cat >"$a/Contents/Info.plist" <<P
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>$id</string><key>CFBundleName</key><string>$name</string>
<key>CFBundleExecutable</key><string>trial</string><key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>1.0.$build</string><key>CFBundleVersion</key><string>$build</string>
<key>LSMinimumSystemVersion</key><string>13.0</string><key>LSUIElement</key><true/>
</dict></plist>
P
  if [ $# = 0 ]; then plist "$a" "$id" "$program" "$name" "$text"; fi
  for p in "$@"; do case "$p" in *:*) program=${p#*:} ;; esac; plist "$a" "$id.${p%%:*}" "$program" "$name" "$text"; done
  bash "$helper" sign "$a" >"$W/sign.log" 2>&1 || cat "$W/sign.log"
}

alone() { # one at a time: the updater puts its keychain on the user's list for a moment
  while ! mkdir "$W/lock" 2>/dev/null; do sleep 0.05; done
  "$@"
  rmdir "$W/lock"
}

now() { date +%H:%M:%S; }

put() { # <name> <build>: the first one just goes there; the next ones as the app's own updater does it
  local app="/Applications/$1.app" s=""
  if [ ! -e "$app" ]; then mv "$W/$1-$2/$1.app" "$app"; else alone bash "$helper" swap 999999 "$app" "$W/$1-$2/$1.app" 0; fi
  echo "build-$2 $(hash "$app")" >>"$W/$1.hashes"
  if [ -e "$app/Contents/MacOS/start" ]; then
    s=", the starter $(hash "$app/Contents/MacOS/start" | cut -c1-12)"
    echo "the-starter-in-build-$2 $(hash "$app/Contents/MacOS/start")" >>"$W/$1.hashes"
  fi
  echo "$(now) build $2 in place ($(hash "$app" | cut -c1-12)$s)"
}

hash() { codesign -dvvv "$1" 2>&1 | sed -n 's/^CDHash=//p'; }

holds() { # <name>: which of its code hashes the login items' database keeps
  local f
  sudo find /private/var/db/com.apple.backgroundtaskmanagement -type f -name '*.btm' >"$W/$1.files" 2>/dev/null
  while read -r f; do # (macOS 27 has more than one)
    sudo cat "$f" >"$W/$1.btm" 2>/dev/null
    python3 db.py "$W/$1.btm" "$W/$1.hashes" "trial.$1" >"$W/$1.said" 2>&1
    grep -q 'items: 0$' "$W/$1.said" && continue
    cp "$W/$1.btm" "$W/$1.its.btm"
    echo "$(now)       macOS keeps: $(tail -1 "$W/$1.said")"
    return
  done <"$W/$1.files"
  echo "$(now)       macOS keeps: nothing found in $(wc -l <"$W/$1.files" | tr -d ' ') files"
}

ask() { # <name> <what> [<plist>]: the app does it, started the way a person starts it
  local out="$W/$1.$RANDOM.out"
  open -n -g -W "/Applications/$1.app" --args "$2" "$out" ${3:+"local.screeen.trial.$1.$3.plist"}
  echo "$(now) $(cat "$out" 2>/dev/null || echo "$2: no answer")${3:+ [$3]}"
}

shows() { # <name> [<plist>]: what launchd has, and whether the agent runs
  local p c
  p=$(launchctl print "gui/$UID/local.screeen.trial.$1${2:+.$2}" 2>&1 | grep -E '^[[:space:]](state|runs|last exit code|last terminating signal|parent bundle version) =|job state|needs LWCR' | sed 's/^[[:space:]]*//' | sed 's/^properties = .*needs LWCR update.*/NEEDS LWCR UPDATE/' | paste -sd, -)
  c=$(pgrep -f "^trial-$1 --agent" | wc -l | tr -d ' ')
  echo "$(now)     agent $([ "$c" = 0 ] && echo "DOES NOT RUN" || echo runs) | ${p:-not in launchd} | $(tail -1 "/tmp/local.screeen.trial.$1.agent" 2>/dev/null)"
  holds "$1"
}

down() { # <name>: the agent ends as a crash would end it
  pkill -9 -f "^trial-$1 --agent"
  echo "$(now) the agent is killed"
}

first() { put "$1" 1; ask "$1" on ${2:-}; sleep 5; shows "$1" ${2:-}; }

A1() { first A1; put A1 2; ask A1 again; sleep 5; shows A1; sleep 20; shows A1; ask A1 again; sleep 5; shows A1; down A1; sleep 14; shows A1; }
A2() { first A2; put A2 2; ask A2 again; sleep 5; shows A2; sleep 20; shows A2; ask A2 again; sleep 5; shows A2; down A2; sleep 14; shows A2; }
A3() { first A3; put A3 2; ask A3 on; sleep 5; shows A3; sleep 20; shows A3; }
A4() { first A4; ask A4 off; sleep 2; put A4 2; ask A4 on; sleep 5; shows A4; sleep 20; shows A4; }
A5() { first A5; ask A5 off; sleep 2; put A5 2; ask A5 on; sleep 5; shows A5; sleep 20; shows A5; }
A6() { first A6 p1; put A6 2; ask A6 off p1; ask A6 on p2; sleep 5; shows A6 p2; sleep 20; shows A6 p2; down A6; sleep 14; shows A6 p2; }
A7() { first A7; put A7 2; down A7; sleep 14; shows A7; ask A7 again; sleep 5; shows A7; }
A8() { first A8; put A8 2; ask A8 again; sleep 5; shows A8; sleep 20; shows A8; put A8 3; down A8; sleep 14; shows A8; }
A9() { first A9 p1; put A9 2; ask A9 off p1; ask A9 on p2; sleep 5; shows A9 p2; put A9 3; down A9; sleep 14; shows A9 p2; }

for s in A1 A3 A4; do make $s 1 same trial; make $s 2 same trial; done
for s in A2 A5; do make $s 1 own trial; make $s 2 own trial; done
make A6 1 same trial p1
make A6 2 same trial p1 p2
make A7 1 same start
make A7 2 same start
make A8 1 same trial
make A8 2 same start
make A8 3 same start
make A9 1 same trial p1
make A9 2 same trial p1:trial p2:start
make A9 3 same trial p1:trial p2:start
for s in A1 A2 A3 A4 A5 A6 A7 A8 A9; do $s >"$W/$s.log" 2>&1 & done
wait
sudo /usr/bin/log show --style compact --start "$T0" --predicate '(process == "kernel" AND eventMessage CONTAINS "Launch Constraint Violation" AND eventMessage CONTAINS "/Applications/A") OR (process == "launchd" AND eventMessage CONTAINS "LWCR" AND eventMessage CONTAINS "screeen.trial") OR (process IN {"backgroundtaskmanagementd","smd","xpcproxy"} AND (eventMessage CONTAINS "aunchItem" OR eventMessage CONTAINS "LWCR"))' >"$W/log.txt" 2>&1
titles=("" "on, updated, off and on (2.2.147's way), left alone, off and on once more; crashed" "the same, with another plist in each build"
  "on, updated, registered over it" "on, off, updated, on" "on, off, updated, on, with another plist in each build"
  "another plist name in each build: the earlier one off, the new one on; crashed" "a starter that is the same in every build: on, updated, crashed; off and on"
  "from no starter to a starter: updated, off and on; updated again, crashed"
  "from no starter to a starter with a plist name of its own: updated, the old one off, the new one on; updated again, crashed")
for i in 1 2 3 4 5 6 7 8 9; do
  echo
  echo "== A$i: ${titles[$i]}"
  { cat "$W/A$i.log"
    grep -E "kernel\[.*Launch Constraint Violation" "$W/log.txt" | grep "/Applications/A$i.app" | sed -E 's/^[0-9-]+ ([0-9:]+)\.[0-9]+ .*(Launch Constraint Violation \([a-z ]+\)).*(\([A-Z][a-z ]+[^)]*\)) launching.*/\1   !! \2 \3/'
    grep -E "launchd\[" "$W/log.txt" | grep "trial.A$i" | sed -E 's/^[0-9-]+ ([0-9:]+)\.[0-9]+ .*:\] (.*)/\1   launchd: \2/' | cut -c1-150
  } | sort -s -k1,1
done
echo
echo "== what an item of the login items' database is (A7's)"
sudo ls -laR /private/var/db/com.apple.backgroundtaskmanagement | cut -c1-150 | head -40
[ -e "$W/A7.its.btm" ] && python3 db.py "$W/A7.its.btm" "$W/A7.hashes" trial.A7 all
sudo sfltool dumpbtm 2>&1 | grep -A 16 -E 'Name: +(start|trial)$' | head -60
echo
echo "== macOS about the rule it makes"
grep -E 'LWCR|equirement' "$W/log.txt" | sed -E 's/^[0-9-]+ [0-9:.]+ +//; s/\[[0-9a-f:]+\]//; s/uuid=[0-9A-F-]+/uuid=…/g' | cut -c1-260 | sort | uniq -c | sort -rn | head -20
echo
echo "== crash reports"
ls ~/Library/Logs/DiagnosticReports 2>/dev/null | grep -i trial | head -20
