#!/bin/bash
# On a GitHub Mac: the trial as an app of its own that may record the screen only, then one that may record sound too.
cd "$(dirname "$0")"
sw_vers -productVersion; uname -m; csrutil status
DB="/Library/Application Support/com.apple.TCC/TCC.db"
rows() { sudo sqlite3 "$DB" "select service,client,client_type,auth_value,auth_reason from access where service in ('kTCCServiceScreenCapture','kTCCServiceAudioCapture') and client like 'hu.%'"; sqlite3 "$HOME/$DB" "select 'user',service,client,auth_value,auth_reason from access where client like 'hu.%'"; }
mkdir -p shots
build() { # <name> <NSAudioCaptureUsageDescription or nothing>
  app=$1.app; mkdir -p $app/Contents/MacOS
  cat > $app/Contents/Info.plist <<P
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>CFBundleIdentifier</key><string>hu.mozizas.$1</string><key>CFBundleExecutable</key><string>trial</string><key>CFBundleName</key><string>$1</string><key>CFBundlePackageType</key><string>APPL</string><key>LSUIElement</key><true/>$2</dict></plist>
P
  xcrun clang++ -std=c++20 -fobjc-arc -O2 -mmacosx-version-min=14.0 -Wno-deprecated-declarations -o $app/Contents/MacOS/trial trial.mm -framework AppKit -framework CoreAudio -framework CoreMedia -framework ScreenCaptureKit || exit 1
  codesign -f -s - $app
}
may() { sudo sqlite3 "$DB" "insert or replace into access (service,client,client_type,auth_value,auth_reason,auth_version,indirect_object_identifier,flags) values ('$1','hu.mozizas.$2',0,2,4,1,'UNUSED',0)"; sudo killall tccd; sleep 1; }
asapp() { rm -f out.log; (sleep 9; screencapture -x "shots/$1-$(uname -m)-$(sw_vers -productVersion).png") & open -W --stdout out.log --stderr out.log $1.app --args "$2"; cat out.log; wait; }
build screenonly "<key>NSAudioCaptureUsageDescription</key><string>Trial</string>"
build nothing "<key>NSAudioCaptureUsageDescription</key><string>Trial</string>"
may kTCCServiceScreenCapture screenonly
asapp screenonly "an app that may record the screen, nothing said about sound"
asapp nothing "an app that may record nothing (the tap has to be silent)"
echo "-- at the end"; rows
log show --last 4m --style compact --predicate 'process == "tccd" AND eventMessage CONTAINS "AudioCapture"' 2>/dev/null | cut -c1-300 | tail -12
