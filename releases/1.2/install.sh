#!/data/data/com.termux/files/usr/bin/bash
# android/install.sh — 在 Termux 里安装 Motoko LTS（arm64 安卓设备，无需 root）
#
# 用法：
#   bash install.sh <rootfs-下载地址> [sha256]
#   MOTOKO_URL=https://… bash install.sh
#
# 依赖：Termux 基础包 + proot（脚本会自动 pkg install）
set -euo pipefail

PREFIX="${PREFIX:-/data/data/com.termux/files/usr}"
MOTOKO_DIR="${MOTOKO_DIR:-$HOME/.motoko}"
URL="${1:-${MOTOKO_URL:-}}"
SHA="${2:-}"

say()  { printf '\033[1m%s\033[0m\n' "$*"; }
die()  { printf '\033[31m错误：%s\033[0m\n' "$*" >&2; exit 1; }

say "Motoko LTS 安装器"
[ -d "${PREFIX:-}" ] || die "请在 Termux 中运行（未检测到 PREFIX 目录）"
[ "$(uname -m)" = "aarch64" ] || die "当前架构 $(uname -m)，Motoko LTS 1.0 仅提供 arm64 镜像"
[ -n "$URL" ] || die "缺少下载地址：bash install.sh <rootfs-url>"

AVAIL_KB=$(df -Pk "$HOME" | awk 'NR==2{print $4}')
[ "${AVAIL_KB:-0}" -ge 3145728 ] || die "可用空间不足 3 GiB（当前 $((AVAIL_KB/1024)) MiB）"

say "[1/5] 安装运行依赖"
pkg install -y proot tar zstd xz-utils curl >/dev/null

say "[2/5] 下载镜像"
mkdir -p "$MOTOKO_DIR"
FILE="$MOTOKO_DIR/$(basename "${URL%%\?*}")"
curl -fL --retry 3 -o "$FILE.part" "$URL"
mv "$FILE.part" "$FILE"

say "[3/5] 校验完整性"
if [ -z "$SHA" ]; then
  if curl -fsL -o "$FILE.sha256" "$URL.sha256" 2>/dev/null; then
    SHA=$(awk '{print $1}' "$FILE.sha256")
  fi
fi
if [ -n "$SHA" ]; then
  echo "$SHA  $FILE" | sha256sum -c - || die "校验失败，镜像可能损坏"
else
  echo "  未提供 sha256，跳过校验（不建议）"
fi

say "[4/5] 解包 rootfs"
if [ -d "$MOTOKO_DIR/rootfs" ]; then
  mv "$MOTOKO_DIR/rootfs" "$MOTOKO_DIR/rootfs.bak.$(date +%Y%m%d%H%M%S)"
  echo "  旧 rootfs 已改名备份"
fi
mkdir -p "$MOTOKO_DIR/rootfs"
case "$FILE" in
  *.zst) tar --zstd -xf "$FILE" -C "$MOTOKO_DIR/rootfs" ;;
  *.xz)  tar -xJf "$FILE" -C "$MOTOKO_DIR/rootfs" ;;
  *)     tar -xzf "$FILE" -C "$MOTOKO_DIR/rootfs" ;;
esac

say "[5/5] 安装启动器"
install -Dm755 "$(dirname "$0")/termux-launcher.sh" "$PREFIX/bin/motoko"
grep -q 'MOTOKO_DIR' "$HOME/.bashrc" 2>/dev/null || \
  printf '\nexport MOTOKO_DIR=%s\n' "$MOTOKO_DIR" >> "$HOME/.bashrc"

rm -f "$FILE" "$FILE.sha256"
say "安装完成"
echo "  启动：motoko            # 进入 Motoko LTS"
echo "  查看：motoko info"
echo "  自检：motoko doctor"
