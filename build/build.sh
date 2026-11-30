#!/bin/bash
# build/build.sh — Motoko LTS 可复现构建脚本
#
# 用法：
#   ./build/build.sh all        # 全流程（x86_64 主机无需 root）
#   ./build/build.sh base       # 只拉取并解包 Ubuntu 24.04 arm64 base
#   ./build/build.sh packages   # 只装包（arm64+root 走 apt，否则走离线装包）
#   ./build/build.sh image      # 品牌 overlay、修补、命令清单、打包
#
# 环境变量：
#   WORK=<dir>        工作目录（默认 /tmp/motoko-build，rootfs 在其下）
#   MIRROR=<url>      Ubuntu ports 镜像加速
#   ZSTD_LEVEL=<n>    压缩等级（默认 12；无 zstd 时自动退回 tar.xz）
#   JOBS=<n>          压缩线程
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(tr -d '[:space:]' < "$ROOT/VERSION")"
ARCH=arm64
FLAVOR="${FLAVOR:-ubuntu}"
case "$FLAVOR" in
  ubuntu)
    BASE_VERSION=24.04.5; CODENAME=noble; BASE_LABEL="Ubuntu 24.04.5 LTS (noble)"
    PM_KIND=apt; BUILD_BASE="ports.ubuntu.com / noble arm64"; ID_LIKE=ubuntu ;;
  debian)
    BASE_VERSION=12; CODENAME=bookworm; BASE_LABEL="Debian GNU/Linux 12 (bookworm)"
    PM_KIND=apt; BUILD_BASE="deb.debian.org / bookworm arm64"; ID_LIKE=debian ;;
  alpine)
    BASE_VERSION=3.20; CODENAME=v3.20; BASE_LABEL="Alpine Linux 3.20"
    PM_KIND=apk; BUILD_BASE="mirrors.ustc.edu.cn/alpine / v3.20"; ID_LIKE=alpine ;;
  *)
    BASE_VERSION=unknown; CODENAME=unknown; BASE_LABEL="${FLAVOR}"; PM_KIND=unknown; BUILD_BASE="${FLAVOR}"; ID_LIKE="${FLAVOR}" ;;
esac
BASE_NAME="${FLAVOR}-${BASE_VERSION}-base-${ARCH}"
BASE_BASEURL="${BASE_BASEURL:-https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release}"
WORK="${WORK:-$ROOT/.build}"
DIST="$ROOT/dist"
ROOTFS="$WORK/rootfs"
TOOLS="$WORK/tools"
STAGE="${1:-all}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 2)}"
ARCHIVE_POOL="${ARCHIVE_POOL:-https://archive.ubuntu.com/ubuntu/pool}"

log() { printf '\033[1m[%s]\033[0m %s\n' "$(date +%H:%M:%S)" "$*"; }
die() { printf '\033[31m构建失败：%s\033[0m\n' "$*" >&2; exit 1; }

mkdir -p "$WORK" "$DIST"

# ---------------------------------------------------------------- 运行器
# arm64 + root → chroot（快）；其余 → proot + qemu（无需 root）
detect_runner() {
  if [ "$(uname -m)" = "aarch64" ] && [ "$(id -u)" = 0 ]; then
    RUNNER=chroot
  else
    RUNNER=proot
  fi
  log "运行器：$RUNNER（宿主 $(uname -m)）"
}

# proot 5.4 需要 glibc ≥ 2.38；老宿主用 noble 的 ld.so 拉起
fetch_host_tools() {
  if [ -x "$TOOLS/proot" ]; then setup_proot_wrap; return 0; fi
  log "下载构建期工具（proot 5.4 / libtalloc / qemu-user-static 8.2）"
  mkdir -p "$TOOLS/deb"
  local d="$TOOLS/deb"
  curl -fsSL -o "$d/proot.deb"      "$ARCHIVE_POOL/universe/p/proot/proot_5.4.0-3_amd64.deb"
  curl -fsSL -o "$d/libtalloc.deb"  "$ARCHIVE_POOL/main/t/talloc/libtalloc2_2.4.2-1build2_amd64.deb"
  curl -fsSL -o "$d/qemu.deb"       "$ARCHIVE_POOL/universe/q/qemu/qemu-user-static_8.2.2+ds-0ubuntu1.20_amd64.deb"
  for f in proot libtalloc qemu; do dpkg-deb -x "$d/$f.deb" "$d/x"; done
  install -m755 "$d/x/usr/bin/proot" "$TOOLS/proot"
  install -m755 "$d/x/usr/bin/qemu-aarch64-static" "$TOOLS/qemu-aarch64-static"
  mkdir -p "$TOOLS/lib"
  find "$d/x" -name 'libtalloc.so*' -exec cp -a {} "$TOOLS/lib/" \;
  setup_proot_wrap
  log "工具就绪：$TOOLS"
}

# 老宿主（glibc < 2.38）需要一套 noble glibc 才能跑 proot 5.4
setup_proot_wrap() {
  [ -x "$TOOLS/noble/usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2" ] && {
    PROOT_WRAP=("$TOOLS/noble/usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2" --library-path
                "$TOOLS/noble/usr/lib/x86_64-linux-gnu:$TOOLS/noble/lib/x86_64-linux-gnu:$TOOLS/lib")
    return 0
  }
  local glibc_ver d="$TOOLS/deb"
  mkdir -p "$d"
  glibc_ver=$(ldd --version 2>/dev/null | head -1 | grep -oE '[0-9]+\.[0-9]+$' || echo 0)
  if awk -v v="$glibc_ver" 'BEGIN{split(v,a,"."); exit !(a[1]*1000+a[2] >= 2038)}'; then
    log "宿主 glibc ${glibc_ver} ≥ 2.38，proot 直接运行"
    PROOT_WRAP=()
  else
    log "宿主 glibc ${glibc_ver} < 2.38，拉取 noble glibc（约 3 MB）"
    mkdir -p "$TOOLS/noble"
    curl -fsSL -o "$d/libc6.deb"    "$ARCHIVE_POOL/main/g/glibc/libc6_2.43-2ubuntu2.7_amd64.deb"
    curl -fsSL -o "$d/libgcc.deb"   "$ARCHIVE_POOL/main/g/gcc-14/libgcc-s1_14.2.0-4ubuntu2~24.04.1_amd64.deb"
    dpkg-deb -x "$d/libc6.deb" "$TOOLS/noble"
    dpkg-deb -x "$d/libgcc.deb" "$TOOLS/noble"
    PROOT_WRAP=("$TOOLS/noble/usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2" --library-path
                "$TOOLS/noble/usr/lib/x86_64-linux-gnu:$TOOLS/noble/lib/x86_64-linux-gnu:$TOOLS/lib")
  fi
}

# 在 rootfs 内执行命令（字符串，经 bash -lc）
in_root() {
  local cmd="$1"
  local envs=(HOME=/root TERM=xterm LANG=C.UTF-8
              PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
              DEBIAN_FRONTEND=noninteractive DEBCONF_NONINTERACTIVE_SEEN=true TZ=Asia/Shanghai)
  if [ "$RUNNER" = chroot ]; then
    chroot "$ROOTFS" /usr/bin/env -i "${envs[@]}" /bin/bash -lc "$cmd"
  else
    # PROOT_NO_SECCOMP=1：proot 的 seccomp 加速与 qemu 组合会让 guest 直接退出(182)
    env PROOT_NO_SECCOMP=1 "${PROOT_WRAP[@]}" \
      "$TOOLS/proot" -0 -q "$TOOLS/qemu-aarch64-static" \
      -r "$ROOTFS" -b /dev -b /proc -b /sys -b /etc/resolv.conf -w /root \
      /usr/bin/env -i "${envs[@]}" /bin/bash -lc "$cmd"
  fi
}

# ---------------------------------------------------------------- 阶段 1
# 自研组装：不使用任何预构建发行版 tar 包，由 bootstrap.sh 从 ports 仓库
# 解析 Motoko 自己的种子清单、下载 deb、解包并重建 dpkg 数据库。
stage_base() {
  log "自研组装 rootfs（不使用 ubuntu-base 预构建包）"
  if [ "$FLAVOR" = alpine ]; then
    "$ROOT/build/bootstrap-alpine.sh" ${BOOTSTRAP_ARGS:-}
  else
    "$ROOT/build/bootstrap.sh" ${BOOTSTRAP_ARGS:-}
  fi
  [ "$RUNNER" = proot ] && install -m755 "$TOOLS/qemu-aarch64-static" "$ROOTFS/usr/bin/" || true
}

# ---------------------------------------------------------------- 阶段 2
stage_packages() {
  [ -d "$ROOTFS/etc" ] || die "缺少 rootfs，请先执行 build.sh base"
  local lists=("$ROOT"/build/packages/*.list) f
  if [ -n "${EXTRA_LISTS:-}" ]; then
    for f in $EXTRA_LISTS; do lists+=("$ROOT/$f"); done
  fi
  local pkgs
  pkgs="$(cat "${lists[@]}" | sed 's/#.*//' | tr -s ' \t' '\n' | grep -v '^$' | sort -u | tr '\n' ' ')"
  log "解析并下载 $(echo "$pkgs" | wc -w) 个包"
  if [ "$RUNNER" = chroot ]; then
    in_root "debconf-set-selections < /tmp/preseed.txt && apt-get update -qq && \
             apt-get install -y --no-install-recommends $pkgs && apt-get clean"
  else
    # 交叉构建：apt 只负责解析与下载，解包与 dpkg 数据库由宿主机完成
    # （qemu 下 dpkg-deb 调用的 tar 子进程会 double free 崩溃）
    in_root "debconf-set-selections < /tmp/preseed.txt && apt-get update -qq && \
             apt-get install -d -y --no-install-recommends $pkgs"
    log "离线解包并重建 dpkg 数据库"
    python3 "$ROOT/build/offline-install.py" "$ROOTFS" "$ROOTFS/var/cache/apt/archives"
    "$ROOT/build/postprocess.sh" "$ROOTFS"
    restore_base_manpages
    in_root "apt-get clean" || true
  fi
  log "包安装完成：$(du -sh "$ROOTFS" | cut -f1)"
}

# ubuntu-base 镜像默认裁掉了 /usr/share/man；从同版本 deb 里补回 base 自带包的联机手册
restore_base_manpages() {
  in_root "mkdir -p /tmp/docs-debs && cd /tmp/docs-debs && \
           apt-get download coreutils bash tar gzip sed grep findutils diffutils util-linux apt dpkg" || return 0
  local d
  for d in "$ROOTFS"/tmp/docs-debs/*.deb; do
    [ -e "$d" ] || continue
    rm -rf /tmp/mk-doc; mkdir -p /tmp/mk-doc
    dpkg-deb -x "$d" /tmp/mk-doc
    [ -d /tmp/mk-doc/usr/share/man ] && cp -a /tmp/mk-doc/usr/share/man/. "$ROOTFS/usr/share/man/"
  done
  rm -rf "$ROOTFS/tmp/docs-debs" /tmp/mk-doc
  echo "  联机手册：$(find "$ROOTFS/usr/share/man" -name '*.gz' | wc -l) 页"
}

# ---------------------------------------------------------------- 阶段 3
# 离线解包会把 merged-usr 的 /bin、/sbin 软链变成实体目录，这里恢复
merge_usr() {
  local d n
  for d in bin sbin; do
    [ -L "$ROOTFS/$d" ] && continue
    [ -d "$ROOTFS/$d" ] || continue
    for f in "$ROOTFS/$d"/*; do
      [ -e "$f" ] || continue
      n="$(basename "$f")"
      if [ ! -e "$ROOTFS/usr/$d/$n" ]; then mv "$f" "$ROOTFS/usr/$d/$n"
      elif cmp -s "$f" "$ROOTFS/usr/$d/$n"; then rm -f "$f"; fi
    done
    rm -rf "$ROOTFS/$d"
    ln -sfn "usr/$d" "$ROOTFS/$d"
  done
}

stage_image() {
  [ -d "$ROOTFS/etc" ] || die "缺少 rootfs，请先执行 build.sh base packages"
  if [ "$FLAVOR" != alpine ]; then
    log "修复 merged-usr 目录结构"
    merge_usr
    log "补齐 alternatives / 时区 / 证书"
    "$ROOT/build/postprocess.sh" "$ROOTFS"
  else
    log "Alpine 底座：保留其原生目录结构（不套 Debian 式 merged-usr 修补）"
    mkdir -p "$ROOTFS/dev" "$ROOTFS/proc" "$ROOTFS/sys" "$ROOTFS/root" "$ROOTFS/tmp" "$ROOTFS/etc/profile.d"
    chmod 1777 "$ROOTFS/tmp" 2>/dev/null || true
    [ -e "$ROOTFS/etc/mtab" ] || ln -s /proc/mounts "$ROOTFS/etc/mtab"
  fi
  log "写入 Motoko 品牌 overlay"
  rm -f "$ROOTFS/usr/bin/which" "$ROOTFS/usr/bin/sponge"
  cp -a "$ROOT/overlay/." "$ROOTFS/"
  if [ "$FLAVOR" = ubuntu ]; then
    # 单发行版：/bin/sh 也指向 bash，全系统只有 bash 一个交互 shell
    ln -sfn bash "$ROOTFS/usr/bin/sh"
    ln -sfn bash "$ROOTFS/bin/sh"
    # 自写包管理器需要可执行位
    [ -f "$ROOTFS/usr/lib/motoko/pkg" ] && chmod 755 "$ROOTFS/usr/lib/motoko/pkg"
    # 自写包管理器的包名索引（补全用）
    mkdir -p "$ROOTFS/var/lib/motoko/pkg/index"
    [ -f "$WORK/pkg-names.txt" ] && cp -f "$WORK/pkg-names.txt" "$ROOTFS/var/lib/motoko/pkg/index/names.txt"
  fi
  cat > "$ROOTFS/etc/os-release" <<OSREL
PRETTY_NAME="Motoko LTS ${VERSION} (Android arm64)"
NAME="Motoko LTS"
VERSION_ID="${VERSION}"
VERSION="${VERSION} (Android arm64)"
ID=motoko
ID_LIKE=${ID_LIKE}
HOME_URL="https://github.com/Quor-a/motoko-lts"
MOTOKO_FLAVOR="${FLAVOR}"
MOTOKO_BASE="${BASE_LABEL}"
OSREL
  printf '%s\n' "${FLAVOR}" > "$ROOTFS/etc/motoko/distro"
  cat > "$ROOTFS/etc/motoko/motd" <<MOTD
  __  __  ___  _____ ___  _  __ __
 |  \/  |/ _ \|_   _/ _ \| |/ /
 | |\/| | (_) | | || (_) |   <
 |_|  |_|\___/  |_| \___/|_|\_\

 Motoko LTS ${VERSION}  ·  ${BASE_LABEL}  ·  ${ARCH}  ·  ${PM_KIND}
 输入 motoko help 查看发行版命令；motoko pkg 使用 ${PM_KIND} 安装/查询软件包。
MOTD
  chmod 755 "$ROOTFS/usr/bin/motoko"
  rm -f "$ROOTFS/usr/bin/qemu-aarch64-static"

  if [ -s "$WORK/pkg-names.txt" ]; then
    mkdir -p "$ROOTFS/usr/lib/motoko"
    cp -f "$WORK/pkg-names.txt" "$ROOTFS/usr/lib/motoko/pkg-names.txt"
    log "包名索引：$(wc -l < "$ROOTFS/usr/lib/motoko/pkg-names.txt" | tr -d ' ') 个候选"
  fi

  log "生成命令清单与包清单"
  find "$ROOTFS/usr/bin" "$ROOTFS/usr/sbin" -maxdepth 1 \( -type f -o -type l \) -printf '%f\n' 2>/dev/null \
    | sort -u > "$ROOTFS/usr/lib/motoko/command-manifest.txt"
  if [ "$FLAVOR" = alpine ]; then
    sed -n 's/^P://p' "$ROOTFS/lib/apk/db/installed" 2>/dev/null \
      | sort -u > "$ROOTFS/usr/lib/motoko/packages.txt"
  else
    awk '/^Package: /{p=$2} /^Version: /{print p"\t"$2}' "$ROOTFS/var/lib/dpkg/status" \
      | sort -u > "$ROOTFS/usr/lib/motoko/packages.txt"
  fi

  # apt 索引占 200MB+，属于“缓存”而非系统内容；剥掉后首启 apt update 会重建
  if [ -d "$ROOTFS/var/lib/apt/lists" ]; then
    log "裁剪 apt 索引缓存（预计省 200MB 解包体积）"
    rm -rf "$ROOTFS/var/lib/apt/lists"
    mkdir -p "$ROOTFS/var/lib/apt/lists/partial"
  fi
  rm -rf "$ROOTFS/var/cache/apt/archives"/*.deb 2>/dev/null || true

  cat >> "$ROOTFS/etc/motoko/motoko.conf" <<EOF
MOTOKO_BUILD_DATE="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
MOTOKO_BUILD_BASE="Motoko 自研 bootstrap（${BUILD_BASE}）"
MOTOKO_PROFILE="${PROFILE:-lean}"
MOTOKO_FLAVOR="${FLAVOR}"
MOTOKO_PM="${PM_KIND}"
MOTOKO_DISTRO="${BASE_LABEL}"
MOTOKO_BASE_NAME="$(echo "$BASE_LABEL" | sed 's/ [0-9].*//')"
MOTOKO_BASE_VERSION="${BASE_VERSION}"
MOTOKO_BASE_CODENAME="${CODENAME}"
EOF

  # /usr/share/doc：只保留版权文件（GPL 合规必需），其余说明文档裁掉
  if [ -d "$ROOTFS/usr/share/doc" ]; then
    log "裁剪 /usr/share/doc（保留 copyright）"
    find "$ROOTFS/usr/share/doc" -mindepth 2 -type f ! -name 'copyright' ! -name 'copyright.*' -delete 2>/dev/null || true
    find "$ROOTFS/usr/share/doc" -mindepth 2 -type d -empty -delete 2>/dev/null || true
  fi

  if [ "${PROFILE:-lean}" = lean ]; then
    log "lean 裁剪：手册/翻译/补全/groff/时区精简"
    rm -rf "$ROOTFS/usr/share/info" "$ROOTFS/usr/share/zsh" "$ROOTFS/usr/share/perl" "$ROOTFS/usr/share/perl5"
    find "$ROOTFS/usr/share/locale" -mindepth 1 -maxdepth 1 -exec rm -rf {} + 2>/dev/null || true
    find "$ROOTFS/usr/share/zoneinfo" -mindepth 1 -maxdepth 1 ! -name UTC ! -name Asia -exec rm -rf {} + 2>/dev/null || true
    find "$ROOTFS/usr/share/zoneinfo/Asia" -mindepth 1 -maxdepth 1 ! -name Shanghai -exec rm -rf {} + 2>/dev/null || true
    rm -rf "$ROOTFS/usr/lib/git-core" "$ROOTFS/usr/lib/7zip" "$ROOTFS/usr/lib/cargo"
  fi

  local base="motoko-lts-${VERSION}-${FLAVOR}-${ARCH}"
  log "打包 rootfs"
  if command -v zstd >/dev/null 2>&1; then
    ( cd "$ROOTFS" && tar --numeric-owner --sort=name -cf - . ) \
      | zstd -"${ZSTD_LEVEL:-12}" -T"$JOBS" -q -o "$DIST/$base.tar.zst"
    ( cd "$DIST" && sha256sum "$base.tar.zst" > "$base.tar.zst.sha256" )
    OUT="$DIST/$base.tar.zst"
  else
    log "未找到 zstd，退回 xz"
    ( cd "$ROOTFS" && XZ_OPT="-T$JOBS -9e" tar --numeric-owner --sort=name -cJf "$DIST/$base.tar.xz" . )
    ( cd "$DIST" && sha256sum "$base.tar.xz" > "$base.tar.xz.sha256" )
    OUT="$DIST/$base.tar.xz"
  fi

  local bytes cmds pkgs sha
  bytes=$(stat -c %s "$OUT"); cmds=$(wc -l < "$ROOTFS/usr/lib/motoko/command-manifest.txt")
  pkgs=$(wc -l < "$ROOTFS/usr/lib/motoko/packages.txt")
  sha=$(cut -d' ' -f1 "$OUT.sha256")
  cat > "$DIST/$base.json" <<EOF
{
  "name": "Motoko LTS",
  "version": "${VERSION}",
  "arch": "${ARCH}",
  "base": "Ubuntu ${BASE_VERSION} LTS (noble)",
  "format": "$(basename "$OUT") (proot 可直接运行，无需 root)",
  "file": "$(basename "$OUT")",
  "bytes": ${bytes},
  "sha256": "${sha}",
  "commands": ${cmds},
  "packages": ${pkgs},
  "built_at": "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
}
EOF
  log "完成：$(basename "$OUT")（$(du -h "$OUT" | cut -f1)）命令 $cmds · 包 $pkgs"
}

detect_runner
case "$STAGE" in
  all)      fetch_host_tools; stage_base; stage_image ;;
  base)     fetch_host_tools; stage_base ;;
  image)    stage_image ;;
  *)        die "未知阶段：$STAGE（可用 all|base|image）" ;;
esac
