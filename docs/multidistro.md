# Motoko LTS 多发行版架构（2.0）

## 设计原则

Motoko LTS 不再绑定 Ubuntu。它是“同一套 Motoko 用户态 + 不同发行版底座”的结构：

- **底座决定 ABI**：每个 flavor 使用自己的 libc、shell、包管理器与仓库，不做跨发行版二进制混装。
- **shell 用底座自己的完整版**：Ubuntu/Debian 的 `/bin/sh` 是 dash，bash 来自各自仓库；Alpine 的 `/bin/sh` 是 busybox ash，bash 用 Alpine 官方 musl 包。不把 Ubuntu 的 glibc bash 拷进 Alpine。
- **包管理原生可用**：apt 底座的 `apt update/install` 直连自己的仓库；Alpine 的 `apk add` 直连 Alpine 仓库。Motoko 只做统一入口，不替换底层。
- **Motoko 层共享**：`motoko` CLI、命令基准清单、motd、profile.d、备份/恢复逻辑三套共用，通过 `MOTOKO_PM` / `MOTOKO_FLAVOR` 分流。

## 构建矩阵

| Flavor | 底座 | 构建方式 | 仓库 | 密钥 |
|---|---|---|---|---|
| `ubuntu` | Ubuntu 24.04.5 LTS (noble) | 自研 apt 组装（逐 deb 解包 + 重建 dpkg 数据库） | ports.ubuntu.com（可换 USTC） | ubuntu-archive-keyring |
| `debian` | Debian 12 (bookworm) | 自研 apt 组装 | deb.debian.org（可换 USTC） | debian-archive-keyring 2025.1 |
| `alpine` | Alpine 3.20 | 官方 minirootfs 起步 + apk 安装 | mirrors.tuna / dl-cdn | Alpine 内置密钥 |

Ubuntu/Debian 不用任何预构建 rootfs；Alpine 没有可逐包解析的 apt 式仓库，只能以官方 bootstrap tarball 为材料，这是该发行版的正常安装方式。

```bash
FLAVOR=ubuntu ./build/build.sh all
FLAVOR=debian ./build/build.sh all
FLAVOR=alpine ./build/build.sh all
```

关键实现点：

- `build/bootstrap.sh` 按 `FLAVOR` 选择 `SUITE` / `MIRROR` / `SEC_MIRROR` / `COMPONENTS` / 归档密钥，并从种子清单里把 `ubuntu-keyring` 换成 `debian-archive-keyring`。
- `build/bootstrap-alpine.sh` 展开 minirootfs、写 `/etc/apk/repositories`，在 qemu+proot 里执行 `apk update` / `apk add`。
- `build/build.sh` 按 flavor 生成 `/etc/os-release`、`/etc/motoko/motoko.conf` 的 `MOTOKO_FLAVOR` / `MOTOKO_PM` / `MOTOKO_DISTRO`，并生成对应 motd。
- 资产名带 flavor：`motoko-lts-<ver>-<flavor>-arm64.tar.xz`。

## CLI 分流

`motoko pkg` 读取 `MOTOKO_PM`：

| 子命令 | apt 底座 | apk 底座 |
|---|---|---|
| `update` | `apt-get update` | `apk update` |
| `install` | `apt-get install` | `apk add` |
| `remove/purge` | `apt-get remove/purge` | `apk del` |
| `search` | `apt-get search` | `apk search` |
| `info` | `apt-cache show` | `apk info -a` |
| `installed` | `dpkg-query` | `apk list -I` |
| `fix` | `dpkg --configure -a` + `apt-get -f install` | `apk fix` |
| `clean` | 清 apt 缓存与索引 | 清 `/var/cache/apk` |
| `autoremove` | `apt-get autoremove` | 无对应概念，提示手工 `apk del` |

`motoko info`、`motoko doctor`、`motoko interp` 均按 flavor 输出：基础发行版、包管理器、shell 家族、DNS 探针域名、包数据库检查项都不同。

## 实测（2026-11-29，x86_64 宿主 qemu 模拟）

| Flavor | 压缩 | 解包 | 包数 | 命令数 | shell 实测 |
|---|---|---|---|---|---|
| Ubuntu | 36.2 MB | ~174 MB | 190 | 574 | bash 5.2.21 / dash 0.5.12 |
| Debian | 39.6 MB | ~294 MB | 195 | 592 | bash 5.2.15 / dash 0.5.12 |
| Alpine | 10.8 MB | ~42 MB | 63 | 230 | bash 5.2.26 (musl) / busybox ash 1.36.1 |

三者均通过 `motoko info`、`motoko pkg status`、`motoko doctor`、`motoko interp` 启动抽测。

## 边界

- 不内置开发工具链；Alpine 上需要编译时装 `build-base`，apt 底座装 `build-essential`。
- Alpine 的 `tar` 来自 busybox/GNU tar 包，`motoko backup` 仍可用；zstd 已装。
- 备份/恢复目前只对 apt 底座做 dpkg 状态校验；Alpine 恢复以 `/etc/os-release` + `/lib/apk/db/installed` 存在为准（后续可加 apk 校验）。
- 所有 flavor 共用 Android 内核，无 systemd、无内核模块。
