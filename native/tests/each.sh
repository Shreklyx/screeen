# Sourced by the workflow's steps that run more than one check (.github/workflows/native.yml): every one of them runs, whatever
# the others said, and no program for longer than LIMIT seconds. The step's last line is `every`: it fails when one of them did.
failed=
try() {
  local status=0
  if [ "$(type -t "$1")" != file ]; then "$@" || status=$? # (a function, `wait`)
  elif [ -x /usr/bin/timeout ]; then /usr/bin/timeout -k 5 "${LIMIT:-300}" "$@" || status=$?
  else perl -e 'alarm shift; exec @ARGV' "${LIMIT:-300}" "$@" || status=$?
  fi
  [ $status = 0 ] && return
  echo "::error::$* (exit $status)"
  failed="$failed
  $* (exit $status)"
}
every() {
  [ -z "$failed" ] && return
  echo "failed:$failed"
  return 1
}
