#!/bin/bash
# On a GitHub Mac: the trial from the shell (it may do everything there), then as an app of its own that may record the
# screen only, then one that may record sound too.
cd "$(dirname "$0")"
sw_vers -productVersion; uname -m; csrutil status
DB="/Library/Application Support/com.apple.TCC/TCC.db"
rows() { sudo sqlite3 "$DB" "select service,client,client_type,auth_value,auth_reason from access where service in ('kTCCServiceScreenCapture','kTCCServiceAudioCapture')"; }
echo "-- who may record here"; rows
app=Trial.app; mkdir -p $app/Contents/MacOS shots
cat > $app/Contents/Info.plist <<'P'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>CFBundleIdentifier</key><string>hu.mozizas.soundtrial</string><key>CFBundleExecutable</key><string>trial</string><key>CFBundleName</key><string>Trial</string><key>CFBundlePackageType</key><string>APPL</string><key>LSUIElement</key><true/><key>NSAudioCaptureUsageDescription</key><string>Trial</string></dict></plist>
P
xcrun clang++ -std=c++20 -fobjc-arc -O2 -mmacosx-version-min=14.0 -Wno-deprecated-declarations -o $app/Contents/MacOS/trial trial.mm -framework Foundation -framework CoreAudio -framework CoreMedia -framework ScreenCaptureKit || exit 1
codesign -f -s - $app
$app/Contents/MacOS/trial "from the shell, 128 samples" 128
NO_DEVICE=1 $app/Contents/MacOS/trial "from the shell, the tap without the output device" 128
may() { sudo sqlite3 "$DB" "insert or replace into access (service,client,client_type,auth_value,auth_reason,auth_version,indirect_object_identifier,flags) values ('$1','hu.mozizas.soundtrial',0,2,4,1,'UNUSED',0)"; sudo killall tccd; sleep 1; }
asapp() { rm -f out.log; (sleep 7; screencapture -x "shots/$3-$(uname -m)-$(sw_vers -productVersion).png") & open -W --stdout out.log --stderr out.log $app --args "$1" "$2"; cat out.log; wait; }
may kTCCServiceScreenCapture
asapp "an app that may record the screen, nothing else" 128 screen
may kTCCServiceAudioCapture
asapp "an app that may record the screen and the sound" 128 both
echo "-- at the end"; rows
