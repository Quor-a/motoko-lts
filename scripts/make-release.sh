#!/bin/bash
# make-release.sh — 把 dist/ 的构建产物整理成一个完整的、可直接发布的 Release 目录
#
# 产物结构（releases/<version>/）：
#   motoko-lts-<ver>-arm64.tar.xz      镜像
#   motoko-lts-<ver>-arm64.tar.xz.sha256
#   motoko-lts-<ver>-arm64.json        构建元数据
#   SHA256SUMS                         所有文件的校验和
#   install.sh                         Termux 安装器
#   termux-launcher.sh                 proot 启动器
#   verify.txt                        构建验证记录
#   RELEASE.md                        发布说明
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(tr -d '[:space:]' < "$ROOT/VERSION")"
ARCH=arm64
BASE="motoko-lts-${VERSION}-${ARCH}"
DIST="$ROOT/dist"
OUT="$ROOT/releases/$VERSION"

[ -f "$DIST/$BASE.tar.xz" ] || { echo "缺少 $DIST/$BASE.tar.xz，请先构建" >&2; exit 1; }

mkdir -p "$OUT"
cp -f "$DIST/$BASE.tar.xz" "$DIST/$BASE.tar.xz.sha256" "$DIST/$BASE.json" "$OUT"/
cp -f "$ROOT/android/install.sh" "$ROOT/android/termux-launcher.sh" "$OUT"/
[ -f "$DIST/verify.txt" ] && cp -f "$DIST/verify.txt" "$OUT"/

cat > "$OUT/RELEASE.md" <<EOF
# Motoko LTS ${VERSION} (arm64)

Android 上的 Linux 发行版用户态：Ubuntu 24.04.5 LTS (noble) 底座，proot 运行，无需 root。
**本版本不内置开发工具链**（无 gcc/g++/make/gdb/python3），需要时 \`motoko pkg install build-essential python3\`。
**1.1 起改为自研组装**：不再解压官方 base tar 包，由 \`build/bootstrap.sh\` 从 ports 仓库按 Motoko 种子清单下载 deb、逐个解包并重建 dpkg 数据库。
**1.2 起默认 slim 档**：vim-tiny 取代完整 vim（省 vim-runtime 36MB + libpython 19MB），去掉 xmlstarlet→libicu(35MB) 与 locales(16MB)，doc 只留版权；解包 327MB、压缩 65MB，178 项基准仍全在。需要完整 vim 语法高亮时用 \`PROFILE=full\` 重建。

## 资产

| 文件 | 说明 |
|---|---|
| \`$(basename "$DIST/$BASE.tar.xz")\` | arm64 rootfs，xz 压缩 |
| \`.sha256\` | 镜像校验和 |
| \`.json\` | 命令数、包数、大小、构建时间 |
| \`install.sh\` | Termux 安装器（自动校验 + 解包 + 装启动器） |
| \`termux-launcher.sh\` | proot 启动器（伪 root、/sdcard、DNS、link2symlink） |
| \`verify.txt\` | 构建验证记录 |

## 安装

\`\`\`bash
pkg install -y proot tar zstd curl
bash install.sh https://<本 Release 资产地址>/$(basename "$DIST/$BASE.tar.xz")
motoko info
motoko cmd check
\`\`\`

## 校验

\`\`\`bash
sha256sum -c SHA256SUMS
\`\`\`
EOF

( cd "$OUT" && sha256sum ./* > SHA256SUMS )
echo "Release 目录就绪：$OUT"
ls -lh "$OUT"
