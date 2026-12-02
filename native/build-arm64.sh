#!/bin/bash
# Cross-compile the Motoko in-process kernel (a64mini + mk + objstore) for
# arm64. Produces both a host-style executable and an Android .so so the same
# kernel source is verified as ARM aarch64, never x86_64.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
NATIVE="$ROOT/native"
NDK="${ANDROID_NDK_ROOT:-/home/user/android-sdk/ndk/29.0.14206865}"
TC="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
GNU_A64="${A64_GCC:-aarch64-linux-gnu-gcc}"

OUT="${1:-$ROOT/android-app/build/arm64}"
mkdir -p "$OUT"

SRC="$NATIVE/a64mini.c $NATIVE/mini.c $NATIVE/../kernel/mk/kernel.c $NATIVE/../kernel/mk/objstore.c $NATIVE/../kernel/host/host.c"
FLAGS="-O2 -Wall -Wextra -DMOTOKO_ENGINE_ONLY -DMOTOKO_MK_BRIDGE"

# arm64 host executable (tested under qemu-aarch64-static on the build host).
"$GNU_A64" $FLAGS -o "$OUT/a64mk" $SRC

# arm64 Android shared object for the APK.
"$TC/aarch64-linux-android24-clang" -shared -fPIC $FLAGS \
    -o "$OUT/libmkexec.so" $SRC

echo "arm64 kernel artifacts:"
file "$OUT/a64mk" "$OUT/libmkexec.so"
