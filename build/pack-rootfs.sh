#!/bin/bash
# build/pack-rootfs.sh — 把 overlay-motoko 合入已装配 rootfs，输出可分发 rootfs 包
#
# 用法：
#   ./build/pack-rootfs.sh              # VERSION 取自仓库 VERSION 文件
#   VERSION=5.8 ./build/pack-rootfs.sh  # 指定版本号
#   ROOTFS=/path/to/rootfs ./build/pack-rootfs.sh
#
# 产物：dist/motoko-lts-<VERSION>-arm64.tar.xz（+ .sha256）
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST="$ROOT/dist"
# 默认沿用 dist 里已有的最高版本号（避免误打包成 legacy 的 VERSION 文件版本）
if [ -z "${VERSION:-}" ]; then
  VERSION=$(ls "$DIST"/*-arm64.tar.xz 2>/dev/null \
      | sed -n 's#.*/motoko-lts-\([0-9][0-9.]*\)-arm64\.tar\.xz#\1#p' | sort -V | tail -1)
  [ -n "$VERSION" ] || VERSION=$(tr -d '[:space:]' < "$ROOT/VERSION")
fi
ROOTFS="${ROOTFS:-$ROOT/.build/alpine/rootfs}"
OVL="$ROOT/overlay-motoko"
NAME="motoko-lts-${VERSION}-arm64"

[ -d "$ROOTFS/usr" ] || { echo "缺少已装配 rootfs：$ROOTFS" >&2; exit 1; }
[ -d "$OVL" ] || { echo "缺少 overlay-motoko" >&2; exit 1; }

echo "[pack] overlay-motoko → $ROOTFS"
cp -a "$OVL/." "$ROOTFS/"

echo "[pack] 校验关键构件"
miss=0
for f in \
    usr/lib/motoko/bin/moinit \
    usr/lib/motoko/bin/moinit-x86 \
    usr/lib/motoko/bin/mux \
    usr/lib/motoko/bin/motoko-mo \
    usr/lib/motoko/bin/mo2x \
    usr/bin/motoko \
    etc/motoko/services.conf ; do
    if [ ! -e "$ROOTFS/$f" ]; then echo "  缺 $f" >&2; miss=1; fi
done
[ "$miss" = 0 ] || exit 1

chmod 755 "$ROOTFS/usr/bin/motoko" "$ROOTFS/usr/lib/motoko/bin/"* 2>/dev/null || true

echo "[pack] 写入版本标识（rootfs 内可查）"
BUILT_AT="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
printf 'ROOTFS_VERSION=%s\nBUILT_AT=%s\nARCH=aarch64\n' "$VERSION" "$BUILT_AT" \
    > "$ROOTFS/etc/motoko-version"
printf 'Motoko LTS %s (Android proot)\n' "$VERSION" > "$ROOTFS/etc/motoko-release"
# os-release 保留的原字段，只同步版本三行（幂等）
if [ -f "$ROOTFS/etc/os-release" ]; then
  sed -i \
    -e "s|^PRETTY_NAME=.*|PRETTY_NAME=\"Motoko LTS $VERSION (Android proot)\"|" \
    -e "s|^VERSION_ID=.*|VERSION_ID=\"$VERSION\"|" \
    -e "s|^VERSION=.*|VERSION=\"$VERSION (Aurora)\"|" \
    "$ROOTFS/etc/os-release"
  grep -q '^MOTOKO_ROOTFS_VERSION=' "$ROOTFS/etc/os-release" \
    && sed -i "s|^MOTOKO_ROOTFS_VERSION=.*|MOTOKO_ROOTFS_VERSION=\"$VERSION\"|" "$ROOTFS/etc/os-release" \
    || printf 'MOTOKO_ROOTFS_VERSION="%s"\n' "$VERSION" >> "$ROOTFS/etc/os-release"
fi
grep -q 'MOTOKO_ROOTFS_VERSION' "$ROOTFS/etc/os-release" || true

echo "[pack] 打包 $NAME.tar.xz"
mkdir -p "$DIST"
( cd "$ROOTFS" && tar --numeric-owner --sort=name -cf - . ) \
    | xz -6 -T0 -c > "$DIST/$NAME.tar.xz"
( cd "$DIST" && sha256sum "$NAME.tar.xz" > "$NAME.tar.xz.sha256" )

echo "[pack] 完成"
ls -l "$DIST/$NAME.tar.xz"
cat "$DIST/$NAME.tar.xz.sha256"
