#!/bin/bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
A="$ROOT/app/src/main/assets/proot"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
BASE=https://packages.termux.dev/apt/termux-main

fetch_deb() { # path out
  curl -fsSL -o "$2" "$BASE/$1"
}

fetch_deb pool/main/p/proot/proot_5.1.107.102_aarch64.deb "$TMP/proot.deb"
fetch_deb pool/main/libt/libtalloc/libtalloc_2.5.0_aarch64.deb "$TMP/talloc.deb"
fetch_deb pool/main/liba/libandroid-shmem/libandroid-shmem_0.7_aarch64.deb "$TMP/shmem.deb"

for d in proot talloc shmem; do
  mkdir -p "$TMP/$d"
  (cd "$TMP/$d" && ar x "$TMP/$d.deb" && tar -xf data.tar.xz)
done
mkdir -p "$A/lib"
cp "$TMP/proot/data/data/com.termux/files/usr/bin/proot" "$A/proot"
cp "$TMP/proot/data/data/com.termux/files/usr/libexec/proot/loader" "$A/loader"
cp "$TMP/talloc/data/data/com.termux/files/usr/lib/libtalloc.so.2.5.0" "$A/lib/libtalloc.so.2"
cp "$TMP/shmem/data/data/com.termux/files/usr/lib/libandroid-shmem.so" "$A/lib/libandroid-shmem.so"
chmod 755 "$A/proot" "$A/loader"
echo "proot assets ready: $A"
