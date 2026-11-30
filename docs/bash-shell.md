# Motoko LTS 的 bash 交互层（2.1）

Motoko 的 bash 不是“装个 bash 就结束”，而是在三个底座上统一了一套可用的交互环境：

| 文件 | 作用 |
|---|---|
| `/etc/bash.bashrc` | 系统级交互配置：历史、提示符、别名、函数、补全、命令未找到处理 |
| `/etc/motoko/inputrc` | readline 键位与补全行为，通过 `bind -f` 载入，不覆盖发行版 `/etc/inputrc` |
| `/etc/profile.d/00-motoko.sh` | 登录 shell：PATH、`MOTOKO_*` 环境变量、补全加载、motd |

## 历史

- `HISTCONTROL=ignoreboth:erasedups`：忽略重复、忽略前导空格、全历史去重。
- `HISTSIZE=5000`、`HISTFILESIZE=10000`，可用 `MOTOKO_HISTSIZE` 覆盖。
- `histappend` + `cmdhist` + `lithist`：多终端追加而不是互相覆盖，多行命令保持为一条。
- 方向键 `↑/↓` 按当前已输入前缀搜索历史（`history-search-backward/forward`）。

## 提示符

- 默认 `root@motoko:/path$`，绿色用户、蓝色路径；窗口标题随目录更新。
- 命令失败时在提示符前显示红色 `[退出码]`，例如 `root@motoko:~[1]$`。
- `MOTOKO_PLAIN_PROMPT=1` 或 `TERM=dumb` 退回纯文本提示符。
- 在 git 仓库内自动显示黄色 `(分支名)`；纯 bash 读 `.git/HEAD`（兼容 worktree 的 `.git` 文件），不依赖 git 二进制。`MOTOKO_PROMPT_GIT=0` 可关闭。
- `PROMPT_COMMAND=__motoko_prompt_command`，不会污染非交互脚本。

## 别名与函数

别名：`ls`（彩色）、`ll/la/l`、`grep --color`、`df/free/du -h`、`ip --color`、`cd -P`、`..`、`...`、`md`、`cls`。

函数：

- `mkcd <目录>`：建目录并进入。
- `extract <压缩包>`：按扩展名分派 `tar.xz/tar.gz/tar.bz2/tar.zst/tar/zip/7z/gz/xz/bz2`，缺工具时给出对应安装命令。
- `pkgof <命令>`：反查命令属于哪个包；apt 用 `dpkg -S`，Alpine 用 `apk info -W`。
- `motoko extract <压缩包> [目录]`：与 `extract` 同语义的正式子命令，非交互脚本里也能用。

## 补全

- 加载发行版自带的 `bash-completion`（Ubuntu/Debian 的 130+ 条规则；Alpine 的 bash-completion 包）。
- 额外注册 `motoko` 子命令补全：`info/version/doctor/cmd/pkg/net/ps/port/extract/backup/restore/clean/storage/shell/interp/help`，并补 `pkg` 动作、`net`/`ps`/`port` 子项。
- `motoko pkg install/remove/info/search/names` 的包名补全：apt 用 `apt-cache pkgnames`，Alpine 读构建期生成的 `/usr/lib/motoko/pkg-names.txt`（避免每次 Tab 扫描 apk 索引）。
- inputrc：补全忽略大小写、`-`/`_` 等价、首次 Tab 列候选、再次 Tab 菜单选择、彩色候选与目录标记、括号粘贴。

## 命令未找到

`command_not_found_handle` 输出命令名，并提示 `motoko cmd find` 或 `motoko pkg install`；不再依赖 `command-not-found` 包。

## 自检

```bash
motoko shell
```

检查 bash 版本、readline、bash-completion 规则数、inputrc 是否生效、`histappend`、`mkcd/extract/pkgof`、`motoko` 补全注册、`PROMPT_COMMAND`、别名与配置文件是否存在。

## 三底座差异

- Ubuntu/Debian：`/bin/sh` 仍是 dash；bash 来自各自仓库；`bind -f` 与 bash-completion 路径一致。
- Alpine：`/bin/sh` 是 busybox ash；bash 是 Alpine 的 musl 包（5.2.26），bash-completion 来自 Alpine 仓库；函数与别名同样生效。

## 镜像源测速与切换

```bash
motoko pkg mirror list          # 候选源
motoko pkg mirror test          # 全部测速，按耗时排序
motoko pkg mirror test tuna     # 只测指定源
motoko pkg mirror use tuna      # 切到 TUNA，留 .motoko.bak
motoko pkg mirror auto          # 全部测速，自动切到最快且 HTTP 200 的源
motoko pkg mirror auto --update # 切换后直接刷新索引与包名表
```

测速目标：apt 底座取 `dists/<VERSION_CODENAME>/Release`，Alpine 取 `v<3.20>/main/aarch64/APKINDEX.tar.gz`，超时 8 秒。切换只改 URL 段，套件/组件保持原样，写临时文件后原子替换。

## 软件源一致性

`motoko pkg status` 和 `motoko shell` 会读取 `/etc/os-release` 的 `VERSION_CODENAME`，逐行比对 apt 源的套件（允许 `-updates` / `-security` / `-backports`）。Debian 底座曾把套件写成 Ubuntu 的 `noble`，导致 `apt update` 全部 404，2.5 已修复并在自检里加了这道闸。

## 作业与历史

提示符在 `jobs -rp` 非空时追加青色 `[&N]`（`MOTOKO_PROMPT_JOBS=0` 关闭），只看运行中的作业，不打扰已停止的。历史默认带 `%F %T` 时间戳，`histgrep <词>` 或 `hg <词>` 直接在当前会话历史里做大小写不敏感搜索；`j` 是 `jobs -l` 的别名。

## 包名索引的维护

`/usr/lib/motoko/pkg-names.txt` 是构建期快照，`motoko pkg update` / `upgrade` 会自动重建它（apt 用 `apt-cache pkgnames`，Alpine 用 `apk list --available`），也可以单独跑 `motoko pkg reindex`。重建走临时文件后原子替换，失败时旧索引保持可用。查询与重建都固定 `LC_ALL=C`，因为索引是纯 ASCII，而 `C.UTF-8` 在部分 rootfs 上读取大文件会触发 glibc 的 double free。
