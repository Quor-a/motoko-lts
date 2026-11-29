#!/usr/bin/env bash
# Motoko LTS 安装器（Termux / arm64 Android，无 root）
# 用法: bash install.sh <tar.xz 的 URL 或本地路径>
set -euo pipefail

SRC="${1:?用法: bash install.sh <motoko-lts-*.tar.xz 的 URL 或本地路径>}"
ROOT="${MOTOKO_ROOT:-$HOME/.motoko/rootfs}"
PREFIX="${PREFIX:-/data/data/com.termux/files/usr}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

command -v proot >/dev/null || { echo "缺少 proot：pkg install -y proot" >&2; exit 1; }
command -v tar   >/dev/null || { echo "缺少 tar：pkg install -y tar" >&2; exit 1; }

echo "→ 获取镜像: $SRC"
case "$SRC" in
  http://*|https://*) curl -fL --retry 3 --progress-bar -o "$TMP/img.tar.xz" "$SRC" ;;
  *) cp "$SRC" "$TMP/img.tar.xz" ;;
esac

# 校验 SHA256（URL 旁有 .sha256 时自动下载）
EXPECTED=""
case "$SRC" in
  http://*|https://*)
    if curl -fLs --retry 2 -o "$TMP/img.sha256" "$SRC.sha256" 2>/dev/null; then
      EXPECTED="$(awk 'NR==1{print $1}' "$TMP/img.sha256")"
    fi ;;
  *)
    [ -f "$SRC.sha256" ] && EXPECTED="$(awk 'NR==1{print $1}' "$SRC.sha256")" ;;
esac
if [ -n "$EXPECTED" ]; then
  ACTUAL="$(sha256sum "$TMP/img.tar.xz" | awk '{print $1}')"
  [ "$ACTUAL" = "$EXPECTED" ] || { echo "SHA256 校验失败" >&2; exit 1; }
  echo "✓ SHA256 校验通过"
else
  echo "! 未取得 .sha256，跳过校验"
fi

echo "→ 解包到 $ROOT"
mkdir -p "$ROOT"
tar -xf "$TMP/img.tar.xz" -C "$ROOT"

mkdir -p "$PREFIX/bin"
cat > "$PREFIX/bin/motoko" <<EOF
#!$PREFIX/bin/bash
exec proot --link2symlink -0 \\
  -r "$ROOT" \\
  -b /dev -b /proc -b /sys \\
  -b /sdcard \\
  -w /root \\
  /usr/bin/env -i HOME=/root TERM="\$TERM" \\
  PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 \\
  /bin/bash -l "\$@"
EOF
chmod +x "$PREFIX/bin/motoko"

echo "✓ 安装完成：直接运行 motoko 进入；motoko info 查看版本"
