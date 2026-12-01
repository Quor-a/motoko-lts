#!/bin/sh
# End-to-end BusyBox checks for the current x86_64 interpreter + mk kernel.
set -eu
ROOT=${MOTOKO_GUEST_ROOT:-/tmp/rfs-full}
MINI=${MINI:-./native/mini}
DYNAMIC=${DYNAMIC_BUSYBOX:-$ROOT/bin/busybox}
STATIC=${STATIC_BUSYBOX:-$ROOT/bin/busybox-static}
OUT=${TMPDIR:-/tmp}/motoko-busybox-smoke.out
ERR=${TMPDIR:-/tmp}/motoko-busybox-smoke.err
[ -x "$MINI" ] && [ -x "$DYNAMIC" ] && [ -x "$STATIC" ] || {
    echo "busybox smoke: missing mini, dynamic busybox, or static busybox" >&2
    exit 2
}
printf 'hello from mk vfs\n' >"$ROOT/hello.txt"

for BOX in "$STATIC" "$DYNAMIC"; do
    MOTOKO_GUEST_ROOT=$ROOT "$MINI" "$BOX" echo hello >"$OUT" 2>"$ERR"
    grep -qx hello "$OUT"
    MOTOKO_GUEST_ROOT=$ROOT "$MINI" "$BOX" cat /hello.txt >"$OUT" 2>"$ERR"
    grep -qx 'hello from mk vfs' "$OUT"
    MOTOKO_GUEST_ROOT=$ROOT "$MINI" "$BOX" ls / >"$OUT" 2>"$ERR"
    grep -qx bin "$OUT"
    grep -qx etc "$OUT"
    grep -qx hello.txt "$OUT"
    MOTOKO_GUEST_ROOT=$ROOT "$MINI" "$BOX" id >"$OUT" 2>"$ERR"
    grep -qx 'uid=1000 gid=1000 groups=1000' "$OUT"
done

echo "busybox-smoke: ok (static+dynamic echo/cat/ls/id)"
