#!/bin/bash
# An update of the Mac app, put in by the app's own script (native/mac/sign_local.sh), with everything that can go wrong
# on the way: whatever happens, there is an app that starts, and it says why it is still the earlier version.
#   mac_update_swap.sh <sign_local.sh>
# The app here is a small one made for the test, in a folder of its own, with a home folder of its own. The keychain is
# never asked: "security", "codesign", "ditto" and "open" are stand-ins that sign ad hoc and start the program directly.
set -u
script=$1
W=$(mktemp -d "${TMPDIR:-/tmp}/zeylu-swap.XXXXXX") || exit 1
W=$(cd "$W" && pwd -P)
trap 'pkill -f "^$W/" 2>/dev/null; chflags -R nouchg "$W" 2>/dev/null; rm -rf "$W"' EXIT
export HOME="$W/home"
app="$W/Applications/Proba.app"
state="$HOME/Library/Application Support/Screen Share"
failures=0

check() { # <what> <command…>
  local what=$1
  shift
  if "$@"; then echo "ok    $what"; else echo "FAIL  $what"; failures=$((failures + 1)); fi
}

mkdir -p "$W/bin" "$W/Applications" "$state/Signing"
: >"$state/Signing/signing.keychain-db" # (the identity is there: none is made)
echo x >"$state/Signing/password"
cat >"$W/bin/security" <<'EOF'
#!/bin/bash
case "$1" in find-identity) echo '  1) 0123456789ABCDEF0123456789ABCDEF01234567 "Screen Share Local Signing"' ;; esac
exit 0
EOF
cat >"$W/bin/codesign" <<'EOF'
#!/bin/bash
case " $* " in
  *" --sign "*) [ -z "${FAIL_SIGN:-}" ] || exit 1; exec /usr/bin/codesign --force --sign - "${@: -1}" ;;
esac
exec /usr/bin/codesign "$@"
EOF
cat >"$W/bin/ditto" <<'EOF'
#!/bin/bash
# a full disk: half of it arrives
[ -z "${FAIL_DITTO:-}" ] || { mkdir -p "$2/Contents"; echo "ditto: No space left on device" >&2; exit 1; }
exec /usr/bin/ditto "$@"
EOF
cat >"$W/bin/open" <<EOF
#!/bin/bash
"\${@: -1}/Contents/MacOS/Proba" >/dev/null 2>&1 &
echo "\${@: -1}" >>"$W/opened"
EOF
chmod +x "$W"/bin/*
export PATH="$W/bin:$PATH"

# the app: says which version ran, takes the waiting file away, and stays a moment – or ends at once
cat >"$W/proba.c" <<'EOF'
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
int main(void) {
  char path[1024];
  snprintf(path, sizeof path, "%s/ran", getenv("HOME"));
  FILE* f = fopen(path, "a");
  if (f) { fprintf(f, "%s\n", VERSION); fclose(f); }
  if (CRASH) abort();
  snprintf(path, sizeof path, "%s/Library/Application Support/Screen Share/update-waits", getenv("HOME"));
  if (!OLD) unlink(path);
  sleep(OLD ? 40 : 2);
  return 0;
}
EOF
make_app() { # <where> <version> <crash 0|1> <identifier> <does not know of the waiting file 0|1>
  rm -rf "$1"
  mkdir -p "$1/Contents/MacOS" "$1/Contents/Resources"
  cc -w -DVERSION="\"$2\"" -DCRASH="$3" -DOLD="${5:-0}" -o "$1/Contents/MacOS/Proba" "$W/proba.c" || exit 1
  cat >"$1/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>CFBundleIdentifier</key><string>$4</string><key>CFBundleExecutable</key><string>Proba</string>
<key>CFBundlePackageType</key><string>APPL</string><key>CFBundleShortVersionString</key><string>$2</string></dict></plist>
EOF
  echo "$2" >"$1/Contents/Resources/adat.txt"
  /usr/bin/codesign --force --sign - "$1" 2>/dev/null
}
id=hu.pelda.proba
make_app "$W/regi.app" 1 0 $id
make_app "$W/uj.app" 2 0 $id
fresh() { # the version before the update in its place, and what was downloaded
  pkill -f "^$W/" 2>/dev/null
  chflags -R nouchg "$W/Applications" 2>/dev/null
  rm -rf "$W/Applications" "$W/jott.app" "$W/opened" "$HOME/ran" "$state/update-outcome" "$state/update-waits"
  mkdir -p "$W/Applications"
  /usr/bin/ditto "$W/regi.app" "$app"
  /usr/bin/ditto "${1:-$W/uj.app}" "$W/jott.app"
}
swap() { env "$@" bash "$script" swap 99999999 "$app" "$W/jott.app" 1; } # (no such process: it has quit)
sum() { (cd "$1" && find . -type f -exec shasum {} + | sort -k2); }
version() { cat "$app/Contents/Resources/adat.txt"; }
alone() { [ "$(ls "$W/Applications")" = Proba.app ]; }
outcome() { [ "$(cat "$state/update-outcome" 2>/dev/null)" = "$1" ]; }
last_ran() { local i; for i in 1 2 3 4 5 6 7 8 9 10; do [ "$(tail -1 "$HOME/ran" 2>/dev/null)" = "$1" ] && return 0; sleep 0.1; done; return 1; }
was=$(sum "$W/regi.app")
kept() { # <why>: the earlier version, to the byte, started again, and it can say why
  check "  the earlier version is there to the byte" [ "$(sum "$app")" = "$was" ]
  check "  … whole" /usr/bin/codesign --verify --deep "$app"
  check "  … nothing else beside it" alone
  check "  … it started again" last_ran 1
  check "  … and knows why ($1)" outcome "$1"
}

fresh
check "a good update goes in" swap A=1
check "  the new version is there" [ "$(version)" = 2 ]
check "  … it started" last_ran 2
check "  … nothing else beside it, nothing to tell" eval 'alone && [ ! -e "$state/update-outcome" ] && [ ! -e "$state/update-waits" ]'

fresh
check "it cannot be signed: it does not go in" eval '! swap FAIL_SIGN=1'
kept signature

fresh
echo "more" >>"$W/jott.app/Contents/Resources/adat.txt"
check "a damaged package does not go in" eval '! swap A=1'
kept package

make_app "$W/mas.app" 2 0 hu.pelda.masik
fresh "$W/mas.app"
check "another app does not go in" eval '! swap A=1'
kept package

fresh
check "a full disk stops it before the app is touched" eval '! swap FAIL_DITTO=1'
kept place

fresh
chflags uchg "$app"
check "a locked app stays" eval '! swap A=1'
chflags nouchg "$app"
kept place

make_app "$W/rossz.app" 2 1 $id
fresh "$W/rossz.app"
check "a new version that does not start gives its place back" eval '! swap A=1'
kept start

fresh
check "a signed copy of itself (the first start)" bash "$script" swap 99999999 "$app" - 1
check "  the same version" eval '[ "$(version)" = 1 ] && last_ran 1 && alone'
fresh
check "… which cannot be made: nothing changes, nothing is told" eval '! FAIL_SIGN=1 bash "$script" swap 99999999 "$app" - 1; [ "$(sum "$app")" = "$was" ] && alone && last_ran 1 && [ ! -e "$state/update-outcome" ]'

if [ $failures = 0 ]; then echo "all passed"; else echo "$failures FAILED"; tail -30 "$HOME/Library/Logs/Screen Share.log"; fi
[ $failures = 0 ]
