#!/bin/bash
# a hidden app, with and without telling macOS that it is busy: how late its threads wake
set -eu
W=$(mktemp -d); cd "$(dirname "$0")"; sw_vers | paste -sd' ' -
for mode in plain busy; do
  a="$W/Trial$mode.app"; mkdir -p "$a/Contents/MacOS"
  cat >"$a/Contents/Info.plist" <<X
<?xml version="1.0" encoding="UTF-8"?><!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd"><plist version="1.0"><dict><key>CFBundleIdentifier</key><string>local.naptrial.$mode</string><key>CFBundleName</key><string>Trial$mode</string><key>CFBundleExecutable</key><string>nap</string><key>CFBundlePackageType</key><string>APPL</string><key>LSMinimumSystemVersion</key><string>13.0</string></dict></plist>
X
  [ $mode = plain ] && xcrun clang++ -std=c++17 -O2 -fobjc-arc nap.mm -framework AppKit -o "$W/nap"
  cp "$W/nap" "$a/Contents/MacOS/nap"; codesign -s - -f "$a" 2>/dev/null
  open -n "$a" --args --mode $mode --out "$W/$mode.txt" --seconds 100
  sleep 1
done
sleep 108
for mode in plain busy; do echo "== $mode"; cat "$W/$mode.txt"; done
echo "== what macOS says of it"
log show --last 3m --style compact --info --predicate 'process == "runningboardd" AND eventMessage CONTAINS "naptrial"' 2>/dev/null >"$W/rb.txt" || true
grep -o 'com.apple.appnap" name:"[A-Za-z0-9]*"' "$W/rb.txt" | sort | uniq -c || true
