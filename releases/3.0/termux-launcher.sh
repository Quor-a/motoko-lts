#!/data/data/com.termux/files/usr/bin/bash
# motoko — Termux 外层启动器：进入 Motoko LTS rootfs
# 安装位置：$PREFIX/bin/motoko（由 android/install.sh 放置）
set -u

MOTOKO_DIR="${MOTOKO_DIR:-$HOME/.motoko}"
ROOTFS="${MOTOKO_ROOTFS:-$MOTOKO_DIR/rootfs}"
PROOT_BIN="${MOTOKO_PROOT:-proot}"
PREFIX="${PREFIX:-/data/data/com.termux/files/usr}"

if [ ! -d "$ROOTFS" ]; then
  echo "motoko: 未找到 rootfs：$ROOTFS" >&2
  echo "请先运行安装脚本，或设置 MOTOKO_ROOTFS 指向已解包的 Motoko LTS。" >&2
  exit 1
fi
if ! command -v "$PROOT_BIN" >/dev/null 2>&1; then
  echo "motoko: 缺少 proot，请执行 pkg install proot" >&2
  exit 1
fi

FLAGS="${MOTOKO_PROOT_FLAGS-}"
if [ -z "$FLAGS" ]; then
  FLAGS="-0"
  # Termux 的 proot 支持 --link2symlink（安卓文件系统不支持的硬链接场景需要）
  "$PROOT_BIN" --help 2>&1 | grep -q -- --link2symlink && FLAGS="$FLAGS --link2symlink"
  "$PROOT_BIN" --help 2>&1 | grep -q -- --kill-on-exit && FLAGS="$FLAGS --kill-on-exit"
  # /proc /dev /sys 必须绑定，否则 ps/top/端口/设备节点都不可用
  FLAGS="$FLAGS -b /dev -b /proc -b /sys"
fi

# Android 上 /etc/resolv.conf 往往是空的；优先用 Termux 自己的 DNS 配置
DNS_BIND=""
[ -f "$PREFIX/etc/resolv.conf" ] && DNS_BIND="-b $PREFIX/etc/resolv.conf:/etc/resolv.conf"

# 安卓共享存储（部分设备为 /storage/emulated/0，个别为 /sdcard）
STORAGE_BIND=""
for p in /storage/emulated/0 /sdcard; do
  [ -d "$p" ] && STORAGE_BIND="$STORAGE_BIND -b $p:/sdcard" && break
done

CMD=()
if [ "$#" -gt 0 ]; then
  case "$1" in
    info|version|doctor|cmd|pkg|apt|storage|help|-h|--help|-v)
      CMD=(/usr/bin/motoko "$@") ;;
    *) CMD=("$@") ;;
  esac
fi

ENTRY=(/bin/bash -l)
if [ "${#CMD[@]}" -gt 0 ]; then ENTRY=("${CMD[@]}"); fi

exec "$PROOT_BIN" $FLAGS $DNS_BIND $STORAGE_BIND \
  -r "$ROOTFS" \
  -b /dev -b /proc -b /sys -b /storage \
  -b "$HOME" \
  -w /root \
  /usr/bin/env -i \
    HOME=/root \
    TERM="${TERM:-xterm-256color}" \
    LANG="${MOTOKO_LANG:-C.UTF-8}" \
    MOTOKO_RUNTIME=proot \
    PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    "${ENTRY[@]}"
