# Motoko LTS

**一个发行版，一个 bash，一个包管理器。**

Motoko LTS 是跑在 Android 上的单一 Linux 用户态：一份 rootfs、一个登录 shell（bash，`/bin/sh` 也指向 bash）、一个统一包管理器 `motoko pkg`。不再拆成 Ubuntu / Debian / Alpine 三种底座，也不需要切换发行版。

主系统来自 Ubuntu 24.04.5 LTS（noble）arm64 仓库，ABI/依赖与 noble 一致。`motoko pkg` 是自写的统一包管理器：它自己下载并解析 Ubuntu 的 `Packages.gz` 和 Alpine 的 `APKINDEX.tar.gz`，自己读 `.deb` 的 ar 头、解 `data.tar.*`，自己解 `.apk`，不调用 apt/dpkg/apk 命令，也不把任何现成包管理器当引擎。

| 包格式 | 索引 | 安装位置 | 依赖处理 |
|---|---|---|---|
| deb（Ubuntu noble） | `dists/noble/*/binary-arm64/Packages.gz` | `/` | 递归解析 `Depends`（`\|` 取第一、去版本约束） |
| apk（Alpine 3.20） | `APKINDEX.tar.gz` | `/opt/alpine` | 递归解析 `D:`，`so:`/`cmd:` 通过 `p:` 提供者反查 |

常用命令：

```bash
motoko pkg update                 # 抓取并解析 deb + apk 索引
motoko pkg search zstd            # 两个格式一起搜
motoko pkg info hello             # 版本、依赖、下载地址、大小
motoko pkg install hello          # 自动装 deb 依赖后解包到 /
motoko pkg install apk:zstd       # 同名包冲突时指定 apk 格式，装到 /opt/alpine
motoko pkg apk install zstd       # 等价写法
motoko pkg upgrade                # 按已装清单对比索引升级
motoko pkg list / remove <包>     # 只管理自己装过的包，不碰系统包
```

deb 与 apk 出现同名包（如 `zstd`）时，默认选 deb；用 `apk:<包名>` 或 `motoko pkg apk …` 指定 apk。仓库地址写在 `/etc/motoko/repos.conf`，每行 `deb <镜像> <套件> <组件…>` 或 `apk <镜像> <分支> <仓库…>`。

## 它是什么

- **发行版形态**：arm64 rootfs（`tar.xz`），在 Android 上通过 proot 运行，不需要 root、不刷机、不虚拟化内核。
- **单 shell**：`/bin/bash` 是登录与交互 shell，`/bin/sh` 指向 bash；输入法、补全、历史、提示符全部由 `/etc/bash.bashrc` + `/etc/motoko/inputrc` 统一提供。
- **单包管理**：`motoko pkg` 是唯一入口，自己抓索引、自己解 deb/apk、自己算依赖；系统里的 apt 只用于构建底座，不再出现在用户命令面。
- **自研组装**：不使用任何预构建 rootfs；`build/bootstrap.sh` 在隔离 apt 工作区里解析依赖、下载 deb、逐个解包并重建 dpkg 数据库。
- **命令完整**：预置 178 项基准命令（POSIX + GNU + 网络 + 归档 + 编辑器），不含编译器/调试器；python3 等按需安装。
- **与手机互通**：`/sdcard` 挂到安卓共享存储，`adb push` 的文件直接可用。
- **品牌与工具**：`/etc/os-release`、`motoko` CLI（`info` / `doctor` / `cmd` / `pkg` / `net` / `ps` / `port` / `backup` / `restore` / `clean` / `storage`）。

## 安装（Termux，arm64 安卓设备）

```bash
pkg install -y proot tar xz-utils curl
bash install.sh https://github.com/Quor-a/motoko-lts/releases/download/v3.0/motoko-lts-3.0-arm64.tar.xz
motoko            # 进入 Motoko LTS
motoko info       # 版本、包数、命令数、存储
motoko pkg status
```

安装器会校验 SHA256、解包到 `~/.motoko/rootfs`、把启动器装到 `$PREFIX/bin/motoko`。

## 仓库结构

```
motoko-lts/
├── build/
│   ├── build.sh              # 可复现构建：组装 → 品牌化 → 裁剪 → 打包
│   ├── bootstrap.sh          # apt 底座自研组装器（ubuntu / debian）
│   ├── bootstrap-alpine.sh   # Alpine 底座：minirootfs + apk 装 bash/工具集
│   ├── offline-install.py    # 宿主侧解包并重建 dpkg 数据库
│   ├── packages/*.list       # 四组清单（基础、核心、网络、文本归档）
│   └── packages.optional/    # 可选开发工具链清单（默认不装）
├── overlay/                  # 品牌层，构建时覆盖到 rootfs
│   ├── etc/os-release        # ID=motoko, ID_LIKE="ubuntu debian"
│   ├── etc/motoko/           # 发行版元数据、motd
│   ├── etc/profile.d/        # 登录环境
│   └── usr/bin/motoko        # 发行版 CLI
├── android/
│   ├── install.sh            # Termux 安装器（校验、解包、装启动器）
│   └── termux-launcher.sh    # proot 启动器（-b /sdcard、DNS、link2symlink）
├── docs/
│   ├── architecture.md       # 运行原理与挂载模型
│   ├── parity.md             # 与 Ubuntu 24.04 的命令覆盖对照
│   └── build.md              # 构建说明
└── dist/                     # 构建产物：rootfs、sha256、元数据 json
```

## bash 交互层

全系统共用一套 Motoko bash 体验：历史去重与跨终端追加、失败命令在提示符显示 `[退出码]`、方向键前缀搜历史、彩色补全、`mkcd` / `extract` / `pkgof` 函数、`motoko` 子命令 Tab 补全、`command_not_found_handle` 安装建议；readline 配置放在 `/etc/motoko/inputrc`，不覆盖发行版自带文件。`motoko shell` 可逐项自检。细节见 `docs/bash-shell.md`。

## 为什么不内置开发工具

镜像默认不带 `gcc/g++/make/gdb`、`pkg-config`、头文件和 `python3/pip`：命令行系统只保证“系统管理 + 网络 + 文本 + 归档”这层能力完整，把几百 MB 的工具链留给需要的人。补装是原生的，不经过模拟：

```bash
motoko pkg install build-essential gdb python3 python3-pip
```

`build/packages.optional/dev-toolchain.list` 就是这份可选清单，构建时可用 `EXTRA_LISTS` 打进去（见 `docs/build.md`）。

## 体积：两个配置档

默认 `PROFILE=slim`，用 `vim-tiny` 提供 `vim/vi/view/vimdiff`，去掉只为完整版 vim 服务的 `vim-runtime`(36MB)、其连带的 `libpython`(19MB)，以及 `xmlstarlet` 经 `libxml2` 带入的 `libicu74`(35MB) 和 `locales`(16MB)；`/usr/share/doc` 只保留版权文件。命令名与 178 项基准一个不少，解包 327MB、压缩 65MB。

需要完整 vim 运行时（语法高亮、大文件语法文件）就切回全量档：

```bash
PROFILE=full ./build/build.sh all
```

`git` 仍会带 perl（Ubuntu 的 git 依赖 perl），这是下一轮可优化的点；`gcc` 等编译器始终不预置。

## 构建

```bash
# 任意 x86_64 Ubuntu 主机即可（proot + qemu-user 交叉构建，无需 root）
./build/build.sh all
```

产物落在 `dist/`：`motoko-lts-2.0-<flavor>-arm64.tar.xz`、`.sha256`、`.json`（含命令数/包数/大小）。

```bash
FLAVOR=ubuntu ./build/build.sh all   # 35 MB / 190 包 / 574 命令
FLAVOR=debian ./build/build.sh all   # 38 MB / 195 包 / 592 命令
FLAVOR=alpine ./build/build.sh all   # 11 MB / 63 包 / 230 命令
```

构建与抽测记录见 `dist/verify.txt`。

## 边界（诚实说明）

- **不提供内核**：用设备自带的 Android 内核，因此不能加载内核模块、不能改内核参数。
- **无 systemd**：容器内没有 PID 1，`systemctl` 不可用；服务请用 `tmux`/`nohup` 或 `supervisord` 自行管理。
- **受限的系统调用**：proot 基于 ptrace，`mount`、`mknod`、原始套接字、部分 `ptrace`/`perf` 能力不可用；`ping` 需用非特权模式（镜像内已配置）。
- **性能**：arm64 设备上 proot 只是路径/身份翻译，不模拟指令，开销约 3%–10%；x86 主机上构建时才需要 qemu 模拟。

## 路线

1. `1.1`：首启向导（`motoko firstboot`）、可选桌面（Xfce via Termux:X11）。
2. `1.2`：slim / full 双档构建（slim 65 MB，去 vim-runtime、libicu、locales）。
3. `1.8`：按官方 ubuntu-base 24.04 补齐解释器（perl-base 5.38.2），新增 `motoko interp` 能力矩阵；分析见 `docs/shell-interpreters.md`。
4. `1.7`：网络/进程/端口/包管理四组子命令（`motoko net|ps|port|pkg`），doctor 增加默认路由与 dpkg 一致性检查，apt 默认不装 Recommends。
5. `1.6`：完整 bash 交互层——bash 5.2 + readline + bash-completion（136 条补全规则）、Motoko 版 `/etc/bash.bashrc`、`motoko shell` 自检；`/bin/sh` 仍为 dash。
4. `1.5`：默认 lean 档，34 MB / 188 包 / 571 命令，对齐 ubuntu-base 的体积量级；slim（65 MB）与 full 仍可选。
6. `1.3`：整机快照 `motoko backup`（zstd 优先，缺 zstd 退回 xz）与 `motoko clean` 空间回收。
7. `1.4`：`motoko restore` 校验并解包快照；doctor 改用真实开伪终端的 pty 探测。
8. `2.0`：曾做多底座实验（Ubuntu / Debian / Alpine）；3.0 起收敛为单一 Motoko LTS。
9. `2.1`：bash 交互层完善（inputrc、历史、失败状态提示符、`mkcd/extract/pkgof`、`motoko` 补全、`motoko shell` 深度自检）。
10. `2.2`：`motoko extract` 正式子命令、`motoko pkg names` 包名索引、`pkg install` 动态包名 Tab 补全、提示符 git 分支段。
11. `2.3`：包名索引随 `pkg update` / `pkg upgrade` 自动刷新，新增 `motoko pkg reindex`；索引查询固定 `LC_ALL=C`，规避 C.UTF-8 下大索引触发的 malloc 崩溃。
12. `2.4`：后台作业计数段 `[&N]`、`histgrep` / `hg` 历史搜索、历史时间戳；shell 自检覆盖作业段。
13. `2.5`：修复 Debian 底座 `/etc/apt/sources.list` 误写成 Ubuntu `noble` 套件的问题（此前 Debian 的 apt update 一直 404）；`pkg status` / `motoko shell` 新增「软件源套件 vs 发行版代号」一致性校验。
14. `2.6`：`motoko pkg mirror list/test/use`，按 Release/APKINDEX 实测耗时选择镜像源，原子替换并留备份。
15. `2.7`：`motoko pkg mirror auto [--update]`，全量测速后自动切换最快源，测速结果缓存到 `/var/cache/motoko/mirror-speed.txt`。
