# Motoko LTS 的 shell 与解释器

## 默认入口

- `/bin/sh` → `/usr/bin/msh`
- `msh` 是 Motoko 登录入口，实际解析交给 bash（`/bin/bash`），使用 `/etc/motoko/mshrc`。
- 系统脚本、`/etc/profile`、`motoko` CLI 的 `#!/bin/bash` 都以 bash 兼容层执行。

## 为什么保留 bash

Motoko 的包脚本、兼容 deb 的 `postinst`、构建脚本大量使用 bash 语法。保留 `/bin/bash` 可以让这些脚本真实运行，而不是把兼容层写成空壳。

## 解释器

- `awk`、`sed`、`grep` 等文本工具来自 Motoko rootfs 的实际二进制。
- 不预置编译器、Python、Node 等语言运行时；需要时通过 `motoko pkg` 安装，或使用 deb/apk 兼容域。
- shell 绑定到 Motoko 身份：提示符、`/etc/os-release`、`/bin/sh` 不会回落到 Ubuntu/Alpine。
