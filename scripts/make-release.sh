#!/bin/bash
# make-release.sh — 单发行版 Release：一个 Motoko LTS，一个 tar.xz
#
# 产物结构（releases/<version>/）：
#   motoko-lts-<ver>-arm64.tar.xz     唯一的系统镜像
#   motoko-lts-<ver>-arm64.tar.xz.sha256
#   motoko-lts-<ver>-arm64.json       元数据
#   SHA256SUMS / install.sh / termux-launcher.sh / verify.txt / RELEASE.md
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(tr -d '[:space:]' < "$ROOT/VERSION")"
ARCH=arm64
FLAVOR="${FLAVOR:-ubuntu}"
DIST="$ROOT/dist"
OUT="$ROOT/releases/$VERSION"
SRC="$DIST/motoko-lts-${VERSION}-${FLAVOR}-${ARCH}.tar.xz"
ASSET="motoko-lts-${VERSION}-${ARCH}.tar.xz"

[ -f "$SRC" ] || { echo "缺少 $SRC，请先构建 $FLAVOR" >&2; exit 1; }
mkdir -p "$OUT"
cp -f "$SRC" "$OUT/$ASSET"
( cd "$OUT" && sha256sum "$ASSET" > "$ASSET.sha256" )

if [ -f "$DIST/motoko-lts-${VERSION}-${FLAVOR}-${ARCH}.json" ]; then
  sed -e "s/motoko-lts-${VERSION}-${FLAVOR}-${ARCH}/${ASSET}/g" \
      "$DIST/motoko-lts-${VERSION}-${FLAVOR}-${ARCH}.json" > "$OUT/motoko-lts-${VERSION}-${ARCH}.json"
fi
cp -f "$ROOT/android/install.sh" "$ROOT/android/termux-launcher.sh" "$OUT"/


cat > "$OUT/RELEASE.md" <<'REL_EOF'
# Motoko LTS @VER@ (arm64 · Android)

**一个发行版，一个 bash，一个包管理器。**

Motoko LTS 不再分成 Ubuntu / Debian / Alpine 三个底座，也不再需要切换发行版。整个系统只有一份 rootfs：

- **一个 shell**：`/bin/bash` 是登录 shell，`/bin/sh` 也指向 bash，全系统不再准备第二套 POSIX shell 作为默认入口。
- **一个包管理器**：`motoko pkg` 是自写的统一包管理器，不封装 apt/apk：
  - 自己下载、解析 Ubuntu 的 `Packages.gz` 与 Alpine 的 `APKINDEX.tar.gz`
  - 自己读 `.deb` 的 ar 头、解 `data.tar.xz/gz/bz2/zst`，自己解 `.apk`
  - 自己递归解析依赖（deb `Depends`、apk `D:` + `so:` 提供者反查）
  - deb 装到 `/`，apk 装到 `/opt/alpine`；一个命令面同时管理两种格式
- **一个镜像**：`motoko-lts-@VER@-arm64.tar.xz`，装完就是一个 Motoko LTS。

**不内置编译器与调试器**（无 gcc/g++/make/gdb/python3）；需要时用 `motoko pkg install` 补装。

## 统一包管理命令

```bash
motoko pkg update                 # 抓取并解析 deb + apk 索引
motoko pkg search zstd            # 两个格式一起搜
motoko pkg info hello             # 版本、依赖、下载地址、大小
motoko pkg install hello          # 自动装 deb 依赖后解包到 /
motoko pkg install apk:zstd       # 同名包冲突时指定 apk，装到 /opt/alpine
motoko pkg upgrade                # 按已装清单对比索引升级
motoko pkg list                   # 本管理器装过的包
motoko pkg remove <包>            # 只删自己装过的包，不碰系统包
```

仓库配置在 `/etc/motoko/repos.conf`：`deb <镜像> <套件> <组件…>` / `apk <镜像> <分支> <仓库…>`。

deb 与 apk 的包名索引、`names` 补全、`reindex` 都保留；仓库统一写在 `/etc/motoko/repos.conf`。

## 3.0 收敛

- 删除 Debian / Alpine 独立资产与 `-<flavor>-` 命名，Release 只发一个 `motoko-lts-@VER@-arm64.tar.xz`。
- 构建仍保留 `FLAVOR` 参数用于内部实验，但正式发布固定 Ubuntu 24.04.5 LTS（noble）。
- `/bin/sh` 改为 bash，`motoko shell` 的说明同步改为单 shell。
- 包管理器改为自写实现：自己抓索引、解 deb/apk、算依赖，一个命令面管两种格式。

## 2.x 能力（全部保留在单系统里）

- `motoko extract`：tar / tar.gz / tar.xz / tar.bz2 / tar.zst / zip / 7z / gz / xz / bz2
- `motoko pkg names [前缀]`：包名索引与 Tab 补全；`update/upgrade` 自动重建索引，`pkg reindex` 手工重建
- `motoko pkg mirror list/test/use/auto`：镜像源测速、切换与自动选优
- bash 交互层：inputrc、历史去重/时间戳、失败命令 `[退出码]`、git 分支段、后台作业 `[&N]`、`histgrep`/`hg`、`mkcd`/`extract`/`pkgof`
- `motoko shell` 深度自检；`motoko doctor` / `net` / `ps` / `port` / `cmd` / `backup` / `restore`

## 安装（Termux / arm64 Android，无需 root）

```bash
pkg install -y proot tar xz-utils curl
bash install.sh https://github.com/Quor-a/motoko-lts/releases/download/v@VER@/motoko-lts-@VER@-arm64.tar.xz
motoko info
motoko pkg status
```

## 校验

```bash
sha256sum -c SHA256SUMS
```

## 体积

单镜像约 36 MB，不含编译器/调试器/语言运行时。
REL_EOF

sed -i "s/@VER@/${VERSION}/g" "$OUT/RELEASE.md"
( cd "$OUT" && sha256sum ./* > SHA256SUMS )
echo "Release 目录就绪：$OUT"
ls -lh "$OUT"
