#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="$(mktemp -d)"
trap 'rm -rf "$BUILD"' EXIT
CXX="${CXX:-c++}"
"$CXX" -std=c++17 -O2 -Wall -Wextra -I"$ROOT/native/common" "$ROOT/native/tests/input_test.cpp" -o "$BUILD/input_test"
"$BUILD/input_test"
echo "Input protocol tests passed. This does not validate OS input injection or two-PC streaming."
