#!/bin/bash
# publish-release.sh — 把 releases/<version>/ 完整推送到 GitHub Releases
#
# 用法：
#   GH_TOKEN=xxx GH_REPO=owner/repo ./scripts/publish-release.sh [tag]
#
# 做的事：
#   1. git push 源码到远端（main）
#   2. 创建（或复用）tag 与 release
#   3. 逐个上传 Release 资产：镜像、sha256、json、SHA256SUMS、install.sh、launcher、verify.txt
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(tr -d '[:space:]' < "$ROOT/VERSION")"
TAG="${1:-v$VERSION}"
REL="$ROOT/releases/$VERSION"
REPO="${GH_REPO:?请设置 GH_REPO=owner/repo}"
TOKEN="${GH_TOKEN:?请设置 GH_TOKEN（需要 repo 权限）}"

[ -d "$REL" ] || { echo "缺少 $REL，先运行 scripts/make-release.sh" >&2; exit 1; }
command -v gh >/dev/null || { echo "需要 GitHub CLI：https://cli.github.com/" >&2; exit 1; }
export GH_TOKEN="$TOKEN"

echo "==> 推送源码"
# 用一次性凭据推送，不写入 .git/config 或 remote URL
git -C "$ROOT" push "https://x-access-token:${TOKEN}@github.com/${REPO}.git" HEAD:main

echo "==> 准备 Release $TAG（$REPO）"
if gh release view "$TAG" --repo "$REPO" >/dev/null 2>&1; then
  echo "  已存在，改为补传缺失资产"
else
  gh release create "$TAG" --repo "$REPO" \
    --title "Motoko LTS $VERSION (arm64)" \
    --notes-file "$REL/RELEASE.md"
fi

echo "==> 上传资产"
for f in "$REL"/motoko-lts-* "$REL/SHA256SUMS" "$REL/install.sh" "$REL/termux-launcher.sh" "$REL/verify.txt" "$REL/RELEASE.md"; do
  [ -f "$f" ] || continue
  echo "  - $(basename "$f") ($(du -h "$f" | cut -f1))"
  gh release upload "$TAG" "$f" --repo "$REPO" --clobber
done

echo "==> 完成：https://github.com/$REPO/releases/tag/$TAG"
