# 命令覆盖对照：Ubuntu 24.04 LTS base vs Motoko LTS

## 口径

- 统计对象：`/usr/bin`、`/usr/sbin`、`/bin`、`/sbin` 下的可执行文件与软链，按文件名去重，不含 shell 内建命令（`cd`、`export` 等）。
- “基准清单”：`overlay/usr/lib/motoko/command-essentials.txt`，178 项覆盖文件、文本、进程、网络、归档、编辑器、终端复用的常用命令；编译器/调试器/语言运行时不在此列（按需安装）。
- Ubuntu 侧数据来自官方 `ubuntu-base-24.04.5-base-arm64.tar.gz`（未安装额外包的最小根文件系统）。

## 结论

| 指标 | Ubuntu 24.04 LTS base | Motoko LTS 1.0 |
|---|---|---|
| 可执行命令总数 | 409 | **851** |
| 基准清单覆盖 | 109 / 178 = **61%** | **178 / 178 = 100%** |
| 开箱即用的网络工具 | 无 `curl`/`wget`，只有 apt 自带的 HTTP 客户端 | `curl`、`wget`、`git`、`ssh`、`scp`、`rsync`、`nc`、`socat`、`tcpdump`、`dig`、`ping`、`traceroute`、`mtr` |
| 进程与系统观测 | `ps`/`top`/`free` 全缺 | `procps` + `psmisc` + `lsof` + `strace` + `htop` |
| 编辑器 | 只有 `vi` 的最小实现（部分 base 甚至无 `vim`） | `vim`、`nano`、`less`、`most`、`tmux`、`screen` |
| 开发链 | 无 | **不预置**；`motoko pkg install build-essential gdb python3` 按需补装（同为 arm64 原生） |
| 数据处理 | `awk`/`sed`/`grep` 之外的 `jq`/`rg`/`fd`/`tree` 缺失 | 全部预置 |

## Ubuntu base 缺少的 89 项基准命令（代表性条目）

| 类别 | 缺失命令 | Motoko 补齐来源 |
|---|---|---|
| 网络 | `curl` `wget` `git` `ssh` `scp` `sftp` `rsync` `nc` `socat` `tcpdump` `dig` `host` `nslookup` `ping` `traceroute` `mtr` `whois` `telnet` `ip` `ss` `ifconfig` `netstat` `route` `arp` | `01-network.list` |
| 进程/系统 | `ps` `top` `free` `vmstat` `pgrep` `pkill` `killall` `pstree` `lsof` `strace` `ltrace` `watch` `htop` `ncdu` `dmesg` `lsblk` `lscpu` | `00-core.list` |
| 文本/数据 | `jq` `yq` `rg` `ag` `fd` `column` `hexdump` `xxd` `sponge` `look` `cal` | `00-core.list` / `02-text-archive.list` |
| 归档 | `7z` `zip` `unzip` `bzip2` `xz` `zstd` `lz4` `cpio` `ar` | `02-text-archive.list` |
| 编辑器/终端 | `vim` `nano` `less` `most` `tmux` `screen` `apropos` | `00-core.list` / `02-text-archive.list` |
| 开发链 | `gcc` `g++` `make` `gdb` `python3` `pip3` | **刻意不预置**，`build/packages.optional/dev-toolchain.list` 保留清单 |

## 为什么不直接装 `ubuntu-desktop` / `ubuntu-standard`

- `ubuntu-standard` 仍不含 `curl`、`git`、`vim`、`build-essential`、`jq` 等，且会拉入 `rsyslog`、`cron` 这类需要 systemd/PID 1 的组件，在 proot 里只会增加体积与故障点。
- `ubuntu-desktop` 约 2 GB，包含 GNOME、Wayland/X11 会话，在 Android 上无法直接运行。
- Motoko 采取“**命令行完整 + 按需 apt**”的最小完整策略：395 MB 压缩包、解包约 1.3 GB，首次 `apt install` 任意桌面/服务包仍然可用。

## 如何在设备上复核

```bash
motoko cmd check                  # 178 项基准命令逐条验证
motoko cmd list | wc -l           # 镜像内命令总数
motoko cmd find <关键词>           # 按名字检索命令
cat /usr/lib/motoko/packages.txt   # 包与版本快照，可逐项审计
```
