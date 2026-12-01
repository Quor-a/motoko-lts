#!/bin/sh
# Smoke test for the dynamic PIE loader. Needs an extracted x86_64 rootfs.
set -eu
ROOT=${MOTOKO_GUEST_ROOT:-/tmp/rfs-full}
BUSYBOX=${BUSYBOX:-$ROOT/bin/busybox}
MINI=${MINI:-./native/mini}
[ -x "$MINI" ] || { echo "build native/mini first" >&2; exit 2; }
[ -x "$BUSYBOX" ] || { echo "no busybox at $BUSYBOX" >&2; exit 2; }
printf 'hello from mk vfs\n' >"$ROOT/hello.txt"
MOTOKO_GUEST_ROOT=$ROOT "$MINI" "$BUSYBOX" echo hello >/tmp/dynamic-smoke.out 2>/tmp/dynamic-smoke.err
grep -qx hello /tmp/dynamic-smoke.out || { cat /tmp/dynamic-smoke.err; exit 1; }
MOTOKO_GUEST_ROOT=$ROOT "$MINI" "$BUSYBOX" cat /hello.txt >/tmp/dynamic-smoke.out 2>/tmp/dynamic-smoke.err
grep -qx 'hello from mk vfs' /tmp/dynamic-smoke.out || { cat /tmp/dynamic-smoke.err; exit 1; }
MOTOKO_GUEST_ROOT=$ROOT "$MINI" "$BUSYBOX" true >/dev/null 2>&1
set +e
MOTOKO_GUEST_ROOT=$ROOT "$MINI" "$BUSYBOX" false >/dev/null 2>&1
rc=$?
set -e
[ "$rc" -eq 1 ] || { echo "false returned $rc" >&2; exit 1; }
echo "dynamic-smoke: ok (echo, cat, true, false)"
