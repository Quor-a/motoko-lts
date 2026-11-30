#!/bin/bash
# bootstrap-alpine.sh — Motoko LTS / Alpine 底座组装器
#
# Alpine 与 Ubuntu/Debian 的差别：没有 apt，包管理是 apk；shell 是 busybox ash，
# 需要 bash 时由 apk 装官方 bash 包（连同 bash-completion）。因此这里用 Alpine
# 官方 minirootfs 作为“底座材料”（相当于 Ubuntu 的 ubuntu-base，但 Alpine 没有
# 可逐包解析的 apt 仓库，只能以它的 bootstrap tarball 起步），随后在 qemu+proot
# 里用 apk 装 Motoko 的通用工具集。
#
# 用法：FLAVOR=alpine WORK=<dir> ./build/bootstrap-alpine.sh [--fresh]
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${WORK:-$ROOT/.build/alpine}"
ROOTFS="$WORK/rootfs"
TOOLS="$WORK/tools"
CACHE="$WORK/cache"
ALPINE_VER="${ALPINE_VER:-3.20}"
ALPINE_POINT="${ALPINE_POINT:-3.20.3}"
MIRROR="${MIRROR:-https://mirrors.tuna.tsinghua.edu.cn/alpine}"
TARBALL="alpine-minirootfs-${ALPINE_POINT}-aarch64.tar.gz"
FRESH=0
[ "${1:-}" = "--fresh" ] && FRESH=1

log() { printf '\033[1m[%s]\033[0m %s\n' "$(date +%H:%M:%S)" "$*"; }
die() { echo "错误：$*" >&2; exit 1; }

[ -x "$TOOLS/proot" ] || die "缺少 proot，请先执行 build.sh（会准备宿主工具）"
[ -x "$TOOLS/qemu-aarch64-static" ] || die "缺少 qemu-aarch64-static"

mkdir -p "$CACHE"
if [ ! -s "$CACHE/$TARBALL" ]; then
  log "下载 Alpine $ALPINE_POINT minirootfs（aarch64）"
  curl -fsSL -o "$CACHE/$TARBALL.part" \
    "$MIRROR/v$ALPINE_VER/releases/aarch64/$TARBALL" || die "下载 Alpine 底座失败"
  mv "$CACHE/$TARBALL.part" "$CACHE/$TARBALL"
fi

if [ "$FRESH" = 1 ] || [ ! -d "$ROOTFS" ]; then
  log "展开 Alpine 底座（$TARBALL）"
  rm -rf "$ROOTFS"; mkdir -p "$ROOTFS"
  tar -xzf "$CACHE/$TARBALL" -C "$ROOTFS" --numeric-owner
fi

# 网络：沿用宿主 DNS；软件源指向国内镜像（main + community）
mkdir -p "$ROOTFS/etc/apk" "$ROOTFS/etc"
cp /etc/resolv.conf "$ROOTFS/etc/resolv.conf" 2>/dev/null || true
cat > "$ROOTFS/etc/apk/repositories" <<EOF
$MIRROR/v$ALPINE_VER/main
$MIRROR/v$ALPINE_VER/community
EOF

run_guest() {
  local loader="$TOOLS/noble/usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2"
  env PROOT_NO_SECCOMP=1 "$loader" \
    --library-path "$TOOLS/noble/usr/lib/x86_64-linux-gnu:$TOOLS/noble/lib/x86_64-linux-gnu:$TOOLS/lib" \
    "$TOOLS/proot" -0 -q "$TOOLS/qemu-aarch64-static" -r "$ROOTFS" \
    -b /dev -b /proc -b /sys -w /root \
    /usr/bin/env -i HOME=/root PATH=/usr/sbin:/usr/bin:/sbin:/bin \
    TERM=xterm-256color LANG=C.UTF-8 "$@"
}

log "apk update（$MIRROR）"
run_guest /bin/sh -c 'apk update' > "$WORK/apk-update.log" 2>&1 || { tail -10 "$WORK/apk-update.log" >&2; die "apk update 失败"; }

log "apk add：bash / bash-completion / 通用工具集"
# Alpine 原生 shell 仍是 busybox ash；这里额外装它自己的 bash 完整包，
# 让 bash 用户拿到 bash + 补全，而不是拿 Ubuntu 的 bash 二进制硬塞。
PKGS="bash bash-completion coreutils procps iproute2 curl ca-certificates jq less \
tar xz zstd grep sed findutils openssl ncurses-terminfo-base"
# shellcheck disable=SC2086
run_guest /bin/sh -c "apk add --no-cache $PKGS" > "$WORK/apk-add.log" 2>&1 \
  || { tail -20 "$WORK/apk-add.log" >&2; die "apk add 失败"; }

log "生成包名索引（供 motoko pkg names / Tab 补全）"
mkdir -p "$ROOTFS/usr/lib/motoko"
run_guest /bin/sh -c 'apk update >/dev/null 2>&1; apk list --available' \
  > "$WORK/apk-available.txt" 2>/dev/null || true
awk 'NF{print $1}' "$WORK/apk-available.txt" \
  | sed -E 's/-[0-9][^ ]*$//' | sort -u \
  > "$ROOTFS/usr/lib/motoko/pkg-names.txt"
rm -rf "$ROOTFS/var/cache/apk"
log "包名索引：$(wc -l < "$ROOTFS/usr/lib/motoko/pkg-names.txt" | tr -d ' ') 个候选"

log "校验 shell 与包管理"
run_guest /bin/sh -c 'echo "ash=$(/bin/busybox | head -1)"; bash --version | head -1; apk --version; ls -l /bin/sh'

n=$(run_guest /bin/sh -c 'apk info | wc -l' | tr -d ' ')
log "组装完成：$(du -sh "$ROOTFS" | cut -f1)，$n 个 apk 包"
