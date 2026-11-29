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

cat > "$OUT/RELEASE.md" <<'REL_EOF'
# Motoko LTS @VER@ (arm64)

Android 上的 Linux 发行版用户态：Ubuntu 24.04.5 LTS (noble) 底座，proot 运行，无需 root。
**本版本不内置开发工具链**（无 gcc/g++/make/gdb/python3），需要时 \`motoko pkg install build-essential python3\`。
**1.1 起改为自研组装**：不再解压官方 base tar 包，由 \`build/bootstrap.sh\` 从 ports 仓库按 Motoko 种子清单下载 deb、逐个解包并重建 dpkg 数据库。
**1.8**：按官方 ubuntu-base 24.04 的包清单补齐解释器：perl-base 5.38.2（与 base 同版本），新增 `motoko interp`（bash 能力矩阵 + 解释器版本/缺失提示）；分析文档 `docs/shell-interpreters.md`。
**1.7**：网络/进程/端口/包管理完善：`motoko net status|dns|ping|route|listen`、`motoko ps top|tree|find|kill|count`、`motoko port list|check`、`motoko pkg status|info|installed|fix|clean|autoremove|mirror`；doctor 增加默认路由与 dpkg 一致性；apt 默认关闭 Recommends/Suggests。
**1.6**：完整 bash 交互层：bash 5.2 + readline + bash-completion（136 条补全规则，Tab 补全可用）、Motoko 版 `/etc/bash.bashrc`（历史/补全/别名/提示符）、登录 shell 的 profile.d 补全、`motoko shell` 自检；`/bin/sh` 保持 dash。
**1.5**：默认 lean 档，34 MB 压缩 / 162 MB 解包 / 188 包 / 571 命令；为压到 ubuntu-base 量级移出 git 与 perl 栈（省 80 MB）、dnsutils 的 libicu 链（36 MB）、7z/fd/file/sudo；按需 `motoko pkg install` 装回。
**1.4**：新增 `motoko restore`：校验快照完整性、目标目录非空即拒绝、解包后以 os-release 与 dpkg 状态判定成功；doctor 的 pty 探测改为 `script` 真实开伪终端。
**1.3**：新增 `motoko backup`（整机快照，zstd -3 优先、缺 zstd 退回 xz，自动排除 /proc /sys /dev /run /sdcard /host-rootfs 与备份文件自身）与 `motoko clean`（清 apt 缓存与索引）；实测 327MB rootfs 快照 91MB，约 90 秒（qemu 模拟环境，真机更快）。
**1.2 起默认 slim 档**：vim-tiny 取代完整 vim（省 vim-runtime 36MB + libpython 19MB），去掉 xmlstarlet→libicu(35MB) 与 locales(16MB)，doc 只留版权；解包 327MB、压缩 65MB，178 项基准仍全在。需要完整 vim 语法高亮时用 \`PROFILE=full\` 重建。

## 资产

| 文件 | 说明 |
|---|---|
| \`@ASSET@\` | arm64 rootfs，xz 压缩 |
| \`.sha256\` | 镜像校验和 |
| \`.json\` | 命令数、包数、大小、构建时间 |
| \`install.sh\` | Termux 安装器（自动校验 + 解包 + 装启动器） |
| \`termux-launcher.sh\` | proot 启动器（伪 root、/sdcard、DNS、link2symlink） |
| \`verify.txt\` | 构建验证记录 |

## 安装

\`\`\`bash
pkg install -y proot tar zstd curl
bash install.sh https://<本 Release 资产地址>/@ASSET@
motoko info
motoko cmd check
\`\`\`

## 校验

\`\`\`bash
sha256sum -c SHA256SUMS
\`\`\`
REL_EOF

sed -i "s/@VER@/${VERSION}/g; s/@ASSET@/$(basename "$DIST/$BASE.tar.xz")/g" "$OUT/RELEASE.md"

( cd "$OUT" && sha256sum ./* > SHA256SUMS )
echo "Release 目录就绪：$OUT"
ls -lh "$OUT"
