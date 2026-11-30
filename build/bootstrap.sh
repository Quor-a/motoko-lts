#!/bin/bash
# bootstrap.sh — Motoko LTS 自研 rootfs 组装器
#
# 与“解压某个预构建发行版 tar 包”的做法不同：这里不用任何现成 rootfs，
# 而是在宿主机上建一个隔离的 apt 工作区，按 Motoko 自己的种子清单从
# ports.ubuntu.com 解析依赖闭包、下载 arm64 deb，再逐个解包并重建 dpkg 数据库。
# 之后由本脚本生成一套最小 /etc 骨架（passwd/group/shadow/hosts/resolv.conf…），
# 最后交给 postprocess.sh 与 build.sh image 做品牌化、打包。
#
# 用法：./build/bootstrap.sh [--fresh]
#   --fresh  丢弃已有 rootfs 与下载缓存，完全重来
#
# 环境变量：WORK（默认 <repo>/.build）、MIRROR（默认 ports.ubuntu.com）、JOBS
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${WORK:-$ROOT/.build}"
ROOTFS="$WORK/rootfs"
BOOT="$WORK/boot"
FLAVOR="${FLAVOR:-ubuntu}"
case "$FLAVOR" in
  ubuntu)
    SUITE=noble; SEC_SUITE=noble-security; UPD_SUITE=noble-updates
    MIRROR="${MIRROR:-http://ports.ubuntu.com/ubuntu-ports}"
    SEC_MIRROR="${SEC_MIRROR:-http://ports.ubuntu.com/ubuntu-ports}"
    COMPONENTS="main restricted universe multiverse"
    KEYRING_DEB="${KEYRING_DEB:-http://archive.ubuntu.com/ubuntu/pool/main/u/ubuntu-keyring/ubuntu-keyring_2023.11.28.1_all.deb}"
    KEYFILE_NAME=ubuntu-archive-keyring.gpg
    ;;
  debian)
    SUITE=bookworm; SEC_SUITE=bookworm-security; UPD_SUITE=bookworm-updates
    MIRROR="${MIRROR:-http://deb.debian.org/debian}"
    SEC_MIRROR="${SEC_MIRROR:-http://deb.debian.org/debian-security}"
    COMPONENTS="main contrib"
    KEYRING_DEB="${KEYRING_DEB:-}"
    KEYFILE_NAME=debian-archive-keyring.gpg
    ;;
  *) die "未知 FLAVOR：$FLAVOR（可用 ubuntu|debian）" ;;
esac
FRESH=0
[ "${1:-}" = "--fresh" ] && FRESH=1

log() { printf '\033[1m[%s]\033[0m %s\n' "$(date +%H:%M:%S)" "$*"; }
die() { echo "错误：$*" >&2; exit 1; }

[ "$(id -u)" = 0 ] || [ -w "$WORK" ] || die "工作区不可写：$WORK"

# ---------- 0) 种子清单：Motoko 自己的三组包 + 最小骨架包 ----------
lists=("$ROOT"/build/packages/*.list)
[ -n "${EXTRA_LISTS:-}" ] && for f in $EXTRA_LISTS; do lists+=("$ROOT/$f"); done
SEEDS="base-files base-passwd debconf"
pkgs="$SEEDS $(cat "${lists[@]}" | sed 's/#.*//' | tr -s ' \t' '\n' | grep -v '^$' | sort -u | tr '\n' ' ')"
pkgs="$(echo "$pkgs" | tr -s ' ')"
# Debian 底座换用它自己的归档密钥包（ubuntu-keyring 在 bookworm 不存在）
if [ "$FLAVOR" = debian ]; then
  pkgs="$(echo "$pkgs" | sed 's/\bubuntu-keyring\b/debian-archive-keyring/g')"
fi

# 精简档：保留命令名与能力边界，去掉“运行时/本地化/XML”这类体积大户
PROFILE="${PROFILE:-lean}"
case "$PROFILE" in
  slim)
    # vim-runtime(36MB) + libpython(19MB) 只为完整版 vim 服务；vim-tiny 仍提供 vim/vi
    # xmlstarlet 会经 libxml2 拉入 libicu74(35MB)
    # locales 16MB；C.UTF-8 由 glibc 内置，不依赖 locale 数据
    pkgs="$(echo "$pkgs" | tr ' ' '\n' | grep -vxE 'vim|xmlstarlet|locales' | tr '\n' ' ') vim-tiny"
    ;;
  lean)
    # 34MB 路线：对齐 ubuntu-base 的体积量级，去掉开发工具与可选增强
    # git(22MB)+perl 栈(58MB，git 与 moreutils 的依赖)、man 手册(16MB)、
    # dnsutils 经 bind9-libs→libxml2→libicu74(36MB)、7zip/rg/fd/file 等可 apt 装回
    pkgs="$(echo "$pkgs" | tr ' ' '\n' | grep -vxE 'vim|xmlstarlet|locales|git|moreutils|dnsutils|bind9-host|p7zip-full|7zip|fd-find|sudo|file|perl|perl-modules-5.38|libperl5.38t64' | tr '\n' ' ') vim-tiny"
    ;;
  full) ;;
  *) die "未知 PROFILE：$PROFILE（可用 lean|slim|full）" ;;
esac
pkgs="$(echo "$pkgs" | tr -s ' ')"

log "配置档：$PROFILE（种子 $(echo "$pkgs" | wc -w) 个）"

if [ "$FRESH" = 1 ]; then
  log "清空工作区（--fresh）"
  rm -rf "$ROOTFS" "$BOOT"
fi

# ---------- 1) 隔离 apt 工作区 ----------
log "准备隔离 apt 工作区"
mkdir -p "$BOOT"/{etc/apt/trusted.gpg.d,etc/apt/preferences.d,var/lib/apt/lists/partial,var/lib/dpkg/{updates,info,triggers,alternatives},var/cache/apt/archives/partial,var/log/apt}
[ -f "$BOOT/var/lib/dpkg/status" ] || : > "$BOOT/var/lib/dpkg/status"

cat > "$BOOT/etc/apt/sources.list" <<EOF
deb $MIRROR $SUITE $COMPONENTS
deb $MIRROR $UPD_SUITE $COMPONENTS
deb $SEC_MIRROR $SEC_SUITE $COMPONENTS
EOF

# 官方归档密钥：优先复用宿主的 ubuntu-keyring，缺失则从仓库取
KEYRING="$BOOT/etc/apt/trusted.gpg.d"
if ! ls "$KEYRING"/*.gpg >/dev/null 2>&1; then
  # ubuntu-archive-keyring.gpg 内含全部归档签名密钥（2012/2018/2021…）
  if [ "$FLAVOR" = debian ]; then
    mkdir -p "$BOOT/tmp"
    ( cd "$BOOT/tmp" \
      && curl -fsSLO https://deb.debian.org/debian/pool/main/d/debian-archive-keyring/debian-archive-keyring_2025.1_all.deb \
      && dpkg-deb -x debian-archive-keyring_2025.1_all.deb kr \
      && cp kr/usr/share/keyrings/debian-archive-keyring.gpg "$KEYRING/debian-archive-keyring.gpg" ) \
      || die "无法取得 debian 归档密钥"
  elif [ -f /usr/share/keyrings/ubuntu-archive-keyring.gpg ]; then
    cp /usr/share/keyrings/ubuntu-archive-keyring.gpg "$KEYRING/ubuntu-archive-keyring.gpg"
  elif ls /etc/apt/trusted.gpg.d/ubuntu-keyring-*.gpg >/dev/null 2>&1; then
    cp /etc/apt/trusted.gpg.d/ubuntu-keyring-*.gpg "$KEYRING/"
  else
    mkdir -p "$BOOT/tmp" && ( cd "$BOOT/tmp" \
      && curl -fsSLO http://archive.ubuntu.com/ubuntu/pool/main/u/ubuntu-keyring/ubuntu-keyring_2023.11.28.1_all.deb \
      && dpkg-deb -x ubuntu-keyring_2023.11.28.1_all.deb kr \
      && cp kr/usr/share/keyrings/ubuntu-archive-keyring.gpg "$KEYRING/ubuntu-archive-keyring.gpg" ) \
      || die "无法取得 ubuntu 归档密钥"
  fi
fi

APT_OPTS=(
  -o "Dir=$BOOT"
  -o "Dir::State=$BOOT/var/lib/apt"
  -o "Dir::Cache=$BOOT/var/cache/apt"
  -o "Dir::Etc::sourcelist=$BOOT/etc/apt/sources.list"
  -o "Dir::Etc::sourceparts=$BOOT/etc/apt/preferences.d"
  -o "Dir::Etc::trusted=$KEYRING/$KEYFILE_NAME"
  -o "Dir::Etc::trustedparts=$KEYRING"
  -o "Dir::State::status=$BOOT/var/lib/dpkg/status"
  -o "APT::Architecture=arm64"
  -o "APT::Architectures=arm64"
  -o "APT::Sandbox::User=$(id -un)"
  -o "APT::Get::List-Cleanup=0"
)

log "拉取 $SUITE / $UPD_SUITE / $SEC_SUITE 索引（$FLAVOR）"
apt-get "${APT_OPTS[@]}" update -qq || die "apt update 失败"

log "生成包名索引（供 motoko pkg names / Tab 补全）"
apt-cache "${APT_OPTS[@]}" pkgnames 2>/dev/null | sort -u > "$WORK/pkg-names.txt" || true
log "包名索引：$(wc -l < "$WORK/pkg-names.txt" | tr -d ' ') 个候选"

log "解析并下载 $(echo "$pkgs" | wc -w) 个种子包的依赖闭包"
# 清空上一个配置档留下的 deb，避免把 full 档的包混进 slim 产物
rm -rf "$BOOT/var/cache/apt/archives"
mkdir -p "$BOOT/var/cache/apt/archives/partial"
if ! apt-get "${APT_OPTS[@]}" install -d -y --no-install-recommends $pkgs > "$WORK/bootstrap-apt.log" 2>&1; then
  tail -25 "$WORK/bootstrap-apt.log" >&2
  die "依赖解析/下载失败（详见 $WORK/bootstrap-apt.log）"
fi
grep -E 'Fetched|Need to get' "$WORK/bootstrap-apt.log" || true

debdir="$BOOT/var/cache/apt/archives"
ndeb=$(ls "$debdir"/*.deb 2>/dev/null | wc -l)
[ "$ndeb" -gt 100 ] || die "下载不完整：只有 $ndeb 个 deb"

# ---------- 2) 解包 + 重建 dpkg 数据库 ----------
log "解包 $ndeb 个 deb 并重建 dpkg 数据库"
mkdir -p "$ROOTFS"
python3 "$ROOT/build/offline-install.py" "$ROOTFS" "$debdir" | tail -1

# ---------- 3) 最小 /etc 骨架（等价于 base-files/base-passwd 的 postinst） ----------
log "生成 /etc 骨架"
skel="$ROOTFS"
mkdir -p "$skel"/{dev,proc,sys,run,tmp,root,home,motoko,srv,mnt,media,opt,etc/profile.d,etc/ld.so.conf.d,etc/alternatives,etc/default,etc/security,etc/apt/apt.conf.d,var/log/apt,var/log/dpkg,var/tmp,var/lib/dpkg/updates,var/lib/apt/lists/partial,var/cache/apt/archives/partial,var/spool/mail,var/opt}
chmod 1777 "$skel/tmp" "$skel/var/tmp"
chmod 700 "$skel/root"

# 账户库：直接取 base-passwd 的 master，postinst 本来也是这么做的
cp -f "$skel/usr/share/base-passwd/passwd.master" "$skel/etc/passwd"
cp -f "$skel/usr/share/base-passwd/group.master"  "$skel/etc/group"
awk -F: '{print $1":*:19000:0:99999:7:::"}' "$skel/etc/passwd" > "$skel/etc/shadow"
chmod 640 "$skel/etc/shadow" "$skel/etc/group"

printf 'motoko\n' > "$skel/etc/hostname"
cat > "$skel/etc/hosts" <<'EOF'
127.0.0.1       localhost
127.0.1.1       motoko
::1             localhost ip6-localhost ip6-loopback
EOF

cat > "$skel/etc/resolv.conf" <<'EOF'
# 首次启动时由 android/termux-launcher.sh 用 Termux 的 DNS 覆盖
nameserver 1.1.1.1
nameserver 8.8.8.8
EOF

cat > "$skel/etc/nsswitch.conf" <<'EOF'
passwd:         files
group:          files
shadow:         files
hosts:          files dns
networks:       files
services:       files
protocols:      files
EOF

cat > "$skel/etc/fstab" <<'EOF'
# Motoko LTS 运行在 proot 中，不能 mount；此文件仅为工具兼容保留
EOF

ln -sfn /proc/mounts "$skel/etc/mtab"

[ -f "$skel/etc/profile" ] || cat > "$skel/etc/profile" <<'EOF'
# /etc/profile — Motoko LTS 全局登录环境
if [ -d /etc/profile.d ]; then
  for i in /etc/profile.d/*.sh; do
    [ -r "$i" ] && . "$i"
  done
  unset i
fi
umask 022
EOF

[ -f "$skel/etc/bash.bashrc" ] || cat > "$skel/etc/bash.bashrc" <<'EOF'
# /etc/bash.bashrc — 交互式 bash 全局配置
[ -n "$PS1" ] || return 0
shopt -s checkwinsize
EOF

printf 'Asia/Shanghai\n' > "$skel/etc/timezone"
printf 'LANG=C.UTF-8\n' > "$skel/etc/default/locale"

cat > "$skel/etc/environment" <<'EOF'
PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
LANG=C.UTF-8
EOF

# apt 源：与构建时一致，装好后可直接 apt update / install
cat > "$skel/etc/apt/sources.list" <<EOF
deb $MIRROR noble main restricted universe multiverse
deb $MIRROR noble-updates main restricted universe multiverse
deb $MIRROR noble-security main restricted universe multiverse
EOF

# dpkg 架构声明（等价 dpkg --add-architecture arm64 的落盘结果）
printf 'arm64\n' > "$skel/var/lib/dpkg/arch"

# machine-id（部分工具要求存在）
head -c 16 /dev/urandom | od -An -tx1 | tr -d ' \n' > "$skel/etc/machine-id"

# ---------- 4) 证书、时区、alternatives、merged-usr ----------
log "后处理（CA / 时区 / alternatives / merged-usr）"
"$ROOT/build/postprocess.sh" "$ROOTFS"

log "组装完成：$(du -sh "$ROOTFS" | cut -f1)，$(grep -c '^Package:' "$ROOTFS/var/lib/dpkg/status") 个包"
