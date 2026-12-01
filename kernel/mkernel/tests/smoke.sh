#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=${TMPDIR:-/tmp}/motoko-mkernel-root
rm -rf "$root"
mkdir -p "$root/dir1"
printf 'hello from guest rootfs\n' > "$root/hello.txt"
printf 'nested\n' > "$root/dir1/nested.txt"
ln -s /etc "$root/outside"
cc -static -O2 -o "$here/static_cat" "$here/../../../native/tests/cat.c"
MOTOKO_GUEST_ROOT="$root" "$here/../mkernel" "$here/static_cat" /hello.txt
MOTOKO_GUEST_ROOT="$root" "$here/../mkernel" "$here/static_cat" /outside/passwd >/dev/null 2>&1 && exit 10 || echo "outside denied: $?"
MOTOKO_GUEST_ROOT="$root" "$here/../mkernel" "$here/static_cat" /../etc/passwd >/dev/null 2>&1 && exit 11 || echo "dotdot denied: $?"
