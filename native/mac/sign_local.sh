#!/bin/bash
# Screen Share for macOS: signs the app with this Mac's own signing identity – made once, kept in a
# keychain of its own – so that macOS remembers what was allowed (screen and system sound recording,
# the password in the keychain, the local network) across updates. The builds are signed "ad hoc", and
# an ad-hoc signature is another identity for every version: macOS would ask again after each update.
#
#   sign_local.sh sign <app>                               signs <app>
#   sign_local.sh swap <pid> <app> <new app | -> <0 | 1>   once <pid> has quit: <new app> or a signed copy of
#                                                          <app> in place of <app>; 1: then starts it
#
# An update goes in only if it is this app, whole, signed, and it comes up. Otherwise the version that was there stays
# (or comes back) and starts again, and says why.
set -u
NAME="Screen Share Local Signing"
DIR="$HOME/Library/Application Support/Screen Share/Signing"
KC="$DIR/signing.keychain-db"
PWF="$DIR/password"
# between this and the app (main_mac.mm)
STATE="$HOME/Library/Application Support/Screen Share"
OUTCOME="$STATE/update-outcome" # why an update did not go in, one word: the version that starts again tells it
WAITS="$STATE/update-waits"     # there until the new version has come up: it takes this away

log() { echo "$(date '+%F %T') $*"; }

# the identity: a self-signed code signing certificate, in a keychain of its own with its password beside it
identity() {
  if [ -f "$KC" ] && [ -f "$PWF" ] && security unlock-keychain -p "$(cat "$PWF")" "$KC" 2>/dev/null &&
    security find-identity -p codesigning "$KC" 2>/dev/null | grep -q "$NAME"; then
    return 0
  fi
  log "making the signing identity"
  rm -rf "$DIR"
  mkdir -p "$DIR" && chmod 700 "$DIR" || return 1
  local pw tmp list ok=1
  pw=$(/usr/bin/openssl rand -hex 16) || return 1 # (no "tr </dev/urandom | head": the app ignores SIGPIPE, and so would tr)
  tmp=$(mktemp -d) || return 1
  cat >"$tmp/c.cnf" <<EOF
[req]
distinguished_name = dn
x509_extensions = ext
prompt = no
[dn]
CN = $NAME
[ext]
basicConstraints = critical, CA:false
keyUsage = critical, digitalSignature
extendedKeyUsage = critical, codeSigning
EOF
  if /usr/bin/openssl req -x509 -newkey rsa:2048 -nodes -days 7300 -keyout "$tmp/k.pem" -out "$tmp/c.pem" -config "$tmp/c.cnf" &&
    /usr/bin/openssl pkcs12 -export -inkey "$tmp/k.pem" -in "$tmp/c.pem" -name "$NAME" -out "$tmp/id.p12" -passout "pass:$pw"; then
    # (creating a keychain puts it on the user's search list: the list goes back to how it was)
    list=$(security list-keychains -d user | tr '\n' ' ')
    if security create-keychain -p "$pw" "$KC"; then
      [ -n "$list" ] && eval "security list-keychains -d user -s $list"
      security set-keychain-settings "$KC" &&
        security unlock-keychain -p "$pw" "$KC" &&
        security import "$tmp/id.p12" -k "$KC" -f pkcs12 -P "$pw" -T /usr/bin/codesign &&
        security set-key-partition-list -S apple-tool:,apple:,codesign: -s -k "$pw" "$KC" >/dev/null &&
        printf %s "$pw" >"$PWF" && chmod 600 "$PWF" && ok=0
    fi
  fi
  rm -rf "$tmp"
  [ $ok = 0 ] || rm -rf "$DIR"
  return $ok
}

sign() {
  identity || { log "no signing identity"; return 1; }
  xattr -cr "$1" 2>/dev/null
  # What launchd starts for the always-available agent goes in as it was built: macOS starts no other one, to the byte
  # (starter.c). Hence no --deep, which signs it anew – the versions up to 2.2.147 still do that to an update.
  local hash list r starter="$1/Contents/Resources/Zeylu"
  if [ -f "$starter" ]; then cp "$starter" "$1/Contents/MacOS/Zeylu" || { log "the agent's starter could not be put in place"; return 1; }; fi
  hash=$(security find-identity -p codesigning "$KC" | awk -v n="\"$NAME\"" 'index($0, n) { print $2; exit }')
  [ -n "$hash" ] || { log "the identity is not in its keychain"; security find-identity -p codesigning "$KC"; return 1; }
  # codesign finds identities on the keychain search list only: ours is on it while it signs
  list=$(security list-keychains -d user | tr '\n' ' ')
  eval "security list-keychains -d user -s \"\$KC\" $list"
  codesign --force --keychain "$KC" --sign "$hash" "$1" && codesign --verify --deep "$1"
  r=$?
  [ -n "$list" ] && eval "security list-keychains -d user -s $list"
  [ $r = 0 ] || { log "signing failed"; security find-identity -p codesigning "$KC"; }
  return $r
}

ident() { /usr/libexec/PlistBuddy -c "Print :$2" "$1/Contents/Info.plist" 2>/dev/null; }

# what came is this app, and whole: its identifier, and every file as it was sealed (the builds are signed ad hoc)
genuine() { # <the installed app> <what came>
  local id
  id=$(ident "$1" CFBundleIdentifier)
  if [ -z "$id" ] || [ "$(ident "$2" CFBundleIdentifier)" != "$id" ]; then log "this is another app: $(ident "$2" CFBundleIdentifier)"; return 1; fi
  codesign --verify --deep --strict "$2" || { log "what came is not whole"; return 1; }
}

# The new one beside the app first: a full disk stops it there, with the app untouched. Then two renames; the app that
# was there waits as $kept until the new one has come up.
put() { # <app> <new app>
  local beside="$1.new-$$"
  if ! ditto "$2" "$beside" || ! codesign --verify --deep "$beside"; then
    log "the new version could not be put beside the app"
    rm -rf "$beside"
    return 1
  fi
  xattr -dr com.apple.quarantine "$beside" 2>/dev/null
  kept="$1.old-$$"
  if mv "$1" "$kept"; then
    mv "$beside" "$1" && return 0
    mv "$kept" "$1"
  fi
  kept=""
  log "the app is locked: it stays"
  rm -rf "$beside"
  return 1
}

# The new version came up: it took $WAITS away. One from before that runs on. One that quit, or that macOS did not start,
# did not come up.
came_up() { # <app>
  local i bin seen=""
  bin="$1/Contents/MacOS/$(ident "$1" CFBundleExecutable)"
  for ((i = 0; i < 100; i++)); do
    [ -f "$WAITS" ] || return 0
    if pgrep -f "^$bin\$" >/dev/null; then seen=1
    elif [ -n "$seen" ] || [ $i -ge 50 ]; then return 1
    fi
    sleep 0.2
  done
  return 0
}

case "${1:-}" in
  sign)
    sign "$2"
    ;;
  swap)
    pid=$2 app=$3 new=$4 start=$5
    mkdir -p "$HOME/Library/Logs"
    exec >>"$HOME/Library/Logs/Screen Share.log" 2>&1
    while kill -0 "$pid" 2>/dev/null; do sleep 0.2; done
    why="" tmp="" kept=""
    if [ "$new" = "-" ]; then
      tmp=$(mktemp -d) && new="$tmp/Screen Share.app" && ditto "$app" "$new" && sign "$new" || why=signature
    elif ! genuine "$app" "$new"; then why=package
    elif ! sign "$new"; then why=signature
    fi
    [ -n "$why" ] || put "$app" "$new" || why=place
    [ -n "$tmp" ] && rm -rf "$tmp"
    if [ "$start" = 1 ] && [ -z "$why" ]; then
      mkdir -p "$STATE" && : >"$WAITS"
      # (-n: while the always-available agent runs, macOS may take it for the app, and start nothing)
      if ! open -n "$app" || ! came_up "$app"; then
        why=start
        log "the new version did not start: the one before it comes back"
        mv "$app" "$app.failed-$$" && mv "$kept" "$app" && rm -rf "$app.failed-$$"
      fi
      rm -f "$WAITS"
    fi
    if [ -z "$why" ]; then
      log "in place: $app"
      [ -n "$kept" ] && rm -rf "$kept"
      exit 0
    fi
    log "the app stays as it was ($why)"
    [ "$4" = "-" ] || { mkdir -p "$STATE" && echo "$why" >"$OUTCOME"; }
    if [ "$start" = 1 ]; then open -n "$app"; fi
    exit 1
    ;;
  *)
    echo "usage: $0 sign <app> | swap <pid> <app> <new app|-> <0|1>" >&2
    exit 2
    ;;
esac
