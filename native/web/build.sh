#!/bin/sh
# Reproducible browser module using wasi-sdk 25.0 (see .github/workflows/web.yml).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${1:-$root/public/ss-web.wasm}
cxx=${CXX:-${WASI_SDK_PATH:-/opt/wasi-sdk}/bin/clang++}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

compile() {
    src=$1
    obj=$2
    shift 2
    "$cxx" --target=wasm32-wasi -O2 -DNDEBUG \
        '-D_LIBCPP_VERBOSE_ABORT(...)=__builtin_trap()' -std=c++17 -fno-exceptions -fno-rtti \
        -I"$root/native/common" -I"$root/native/core" -c "$src" -o "$tmp/$obj.o" "$@"
}

compile "$here/ss_web.cpp" ss_web
compile "$here/pixel_web.cpp" pixel_web -msimd128
compile "$root/native/common/pixel_lossless.cpp" pixel_lossless -msimd128
compile "$root/native/common/lossless.cpp" lossless
compile "$root/native/common/spatial.cpp" spatial
compile "$root/native/core/crypto_core.cpp" crypto_core -O3 -msimd128

"$cxx" --target=wasm32-wasi -mexec-model=reactor -fno-exceptions -Wl,--gc-sections \
    -Wl,--strip-all -Wl,-z,stack-size=1048576 -Wl,--max-memory=536870912 \
    -o "$tmp/ss-web.wasm" "$tmp"/*.o
cp "$tmp/ss-web.wasm" "$out"
echo "$out: $(wc -c <"$out") bytes"
