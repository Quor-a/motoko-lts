#!/bin/bash
# make-release.sh — 把 dist/ 的多发行版产物整理成一个完整的 Release 目录
#
# 产物结构（releases/<version>/）：
#   motoko-lts-<ver>-ubuntu-arm64.tar.xz   Ubuntu 底座（apt / bash / dash）
#   motoko-lts-<ver>-debian-arm64.tar.xz   Debian 底座（apt / bash / dash）
#   motoko-lts-<ver>-alpine-arm64.tar.xz   Alpine 底座（apk / bash / ash）
#   *.sha256 / *.json                     各自校验和与元数据
#   SHA256SUMS                            所有文件的校验和
#   install.sh                            Termux 安装器
#   termux-launcher.sh                    proot 启动器
#   verify.txt                            构建验证记录
#   RELEASE.md                            发布说明
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(tr -d '[:space:]' < "$ROOT/VERSION")"
ARCH=arm64
FLAVORS="${FLAVORS:-ubuntu debian alpine}"
DIST="$ROOT/dist"
OUT="$ROOT/releases/$VERSION"

mkdir -p "$OUT"
for f in $FLAVORS; do
  BASE="motoko-lts-${VERSION}-${f}-${ARCH}"
  [ -f "$DIST/$BASE.tar.xz" ] || { echo "缺少 $DIST/$BASE.tar.xz，请先构建 $f" >&2; exit 1; }
  cp -f "$DIST/$BASE.tar.xz" "$DIST/$BASE.tar.xz.sha256" "$DIST/$BASE.json" "$OUT"/
done
cp -f "$ROOT/android/install.sh" "$ROOT/android/termux-launcher.sh" "$OUT"/
[ -f "$DIST/verify.txt" ] && cp -f "$DIST/verify.txt" "$OUT"/

cat > "$OUT/RELEASE.md" <<'REL_EOF'
# Motoko LTS @VER@ (arm64 · Android)

同一个 Motoko 用户态，三种发行版底座。**每个底座保留自己的原生 shell 与包管理器**，不互相顶替：

| 资产 | 底座 | shell | 包管理 | 压缩体积 |
|---|---|---|---|---|
| `motoko-lts-@VER@-ubuntu-arm64.tar.xz` | Ubuntu 24.04.5 LTS (noble) | bash 5.2 + dash（/bin/sh） | apt / dpkg | 36.7 MB |
| `motoko-lts-@VER@-debian-arm64.tar.xz` | Debian 12 (bookworm) | bash 5.2 + dash（/bin/sh） | apt / dpkg | 39.9 MB |
| `motoko-lts-@VER@-alpine-arm64.tar.xz` | Alpine 3.20 | bash 5.2（apk 原生包）+ busybox ash（/bin/sh） | apk | 8.7 MB |

**本版本不内置开发工具链**（无 gcc/g++/make/gdb/python3），需要时用各自包管理器装（apt 或 apk）。

**2.6 镜像源测速与切换**
- `motoko pkg mirror list`：列出 USTC / TUNA / 阿里云 / 华为云 / 官方源。
- `motoko pkg mirror test [名称…]`：用 curl 实测 `dists/<代号>/Release`（Alpine 测 `APKINDEX.tar.gz`）的 HTTP 状态、耗时与速度，按耗时排序。
- `motoko pkg mirror use <名称|URL>`：原子替换 `sources.list` 或 `repositories`，备份为 `.motoko.bak`，切换后自动跑套件一致性校验。
- Tab 补全支持 `pkg mirror <Tab>` 的 show/list/test/use。

**2.5 Debian 软件源修复**
- 修复 Debian 12 底座 `/etc/apt/sources.list` 被硬编码成 Ubuntu `noble` 套件的问题：Debian 镜像现在正确使用 `bookworm` / `bookworm-updates` / `bookworm-security`（`main contrib`），`apt update` 不再 404。
- `debian-archive-keyring` 的 `.asc` 密钥在精简镜像里会被 apt 退回 `apt-key`（没有 gnupg 时直接失败），构建后处理已换成二进制 `.gpg` 供 gpgv 直接读取。
- `motoko pkg status` 与 `motoko shell` 新增软件源套件/发行版代号一致性校验，装错源会直接报红。

**2.4 作业控制与历史体验**
- 提示符新增后台作业计数段 `[&N]`（纯 bash 内建统计，`MOTOKO_PROMPT_JOBS=0` 可关）。
- 新增 `histgrep <关键词>` 与别名 `hg`，不依赖 fzf；历史默认带 `%F %T` 时间戳。
- `motoko shell` 自检新增作业计数段与 `histgrep` 检查。

**2.3 索引自维护**
- `motoko pkg update` / `upgrade` 在软件源刷新后自动重建 `/usr/lib/motoko/pkg-names.txt`，补全不会停留在旧包名。
- 新增 `motoko pkg reindex` 手工重建索引；失败保留旧索引，不影响包管理。
- 索引查询与重建统一 `LC_ALL=C`（纯 ASCII 包名），规避 C.UTF-8 下大索引触发的 glibc malloc 崩溃。

**2.2 包名补全与 extract**
- 新增 `motoko extract <压缩包> [目录]`：tar/tar.gz/tar.xz/tar.bz2/tar.zst/zip/7z/gz/xz/bz2，非交互脚本可用。
- 新增 `motoko pkg names [前缀]`：apt 用 `apt-cache pkgnames`；Alpine 读构建期生成的 `/usr/lib/motoko/pkg-names.txt`（约 2 万条，Tab 补全不再扫描 apk 索引）。
- bash 补全：`pkg install/remove/info/search/names` 支持动态包名补全。
- 提示符新增 git 分支段（纯 bash 读 `.git/HEAD`，不依赖 git 二进制），`MOTOKO_PROMPT_GIT=0` 可关。

**2.1 bash 交互层完善**
- `/etc/motoko/inputrc`：补全忽略大小写、连字符等价、候选彩色标记、菜单补全；方向键改为按前缀搜索历史，Ctrl+左右按词跳转；关闭响铃、开启括号粘贴。
- `/etc/bash.bashrc`：历史去重（`erasedups`）+ `histappend` / `globstar` / `cdspell` / `dirspell`；失败命令在提示符显示 `[退出码]`；`ls` 默认彩色；窗口标题随目录更新。
- 交互函数：`mkcd`（建目录并进入）、`extract`（tar/xz/gz/bz2/zip/7z 统一解包）、`pkgof`（命令反查所属包，apt/apk 双实现）。
- `motoko` 子命令 Tab 补全（info/pkg/net/ps/port/cmd…，含 pkg 动作与网络/进程子项）。
- `motoko shell` 自检扩展到 inputrc、历史、交互函数、补全注册、`PROMPT_COMMAND`。

**2.0 多发行版架构**
- `FLAVOR=ubuntu|debian|alpine` 一套构建脚本产出三种 rootfs；资产名带 flavor，互不混淆。
- Ubuntu/Debian 仍走自研 apt 组装（下载 deb → 逐个解包 → 重建 dpkg 数据库），只是把仓库、套件、归档密钥参数化：`ports.ubuntu.com/noble` 与 `deb.debian.org/bookworm`。
- Alpine 走它自己的 bootstrap：官方 minirootfs 起步，再用 **apk** 装 bash / bash-completion / coreutils / procps / iproute2 等；`/bin/sh` 保持 busybox ash，bash 是 Alpine 官方编译的 musl 版（`aarch64-alpine-linux-musl`），不是把 Ubuntu 的 glibc bash 硬塞进去。
- `motoko pkg` 按 `MOTOKO_PM` 自动分流：apt 分支保留原有 update/install/status/fix/clean/autoremove；apk 分支映射为 `apk update/add/del/search/info/fix`。
- `motoko info` / `motoko doctor` / `motoko interp` 均按底座显示（基础发行版、包管理器、shell 家族）。
- motd 与 `/etc/os-release` 由构建脚本按 flavor 生成。

**1.8**：按官方 ubuntu-base 24.04 的包清单补齐解释器 perl-base 5.38.2，新增 `motoko interp`；分析文档 `docs/shell-interpreters.md`。
**1.7**：`motoko net status|dns|ping|route|listen`、`ps top|tree|find|kill|count`、`port list|check`、`pkg status|info|installed|fix|clean|autoremove|mirror`。
**1.6**：完整 bash 交互层：bash-completion（136 条规则）、Motoko 版 `/etc/bash.bashrc`、登录 shell 补全、`motoko shell`。
**1.5**：默认 lean 档，34 MB 路线，对标 ubuntu-base。
**1.1 起自研组装**：不再解压官方 Ubuntu base tar 包。

## 安装（Termux / arm64 Android，无需 root）

```bash
pkg install -y proot tar xz-utils curl
# 选一个底座（示例：Debian）
bash install.sh https://github.com/Quor-a/motoko-lts/releases/download/v@VER@/motoko-lts-@VER@-debian-arm64.tar.xz
motoko info
motoko cmd check
motoko pkg status
```

## 校验

```bash
sha256sum -c SHA256SUMS
```
REL_EOF

sed -i "s/@VER@/${VERSION}/g" "$OUT/RELEASE.md"

( cd "$OUT" && sha256sum ./* > SHA256SUMS )
echo "Release 目录就绪：$OUT"
ls -lh "$OUT"
