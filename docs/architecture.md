# Motoko LTS 架构说明

## 1. 定位

Motoko LTS 不是“再造一个内核”，而是在 **Android 上获得一个完整、可 apt 的 Ubuntu 用户态**：

```
┌────────────────────────────────────────────────────┐
│ Android 应用（Termux）                              │
│  └─ $PREFIX/bin/motoko  ← 外层启动器（bash）        │
│      └─ proot 5.4                                   │
│          ├─ 路径翻译：/ → ~/.motoko/rootfs          │
│          ├─ 身份映射：uid/gid 1234 → 0（伪 root）   │
│          └─ 绑定挂载：/dev /proc /sys /sdcard $HOME │
│              └─ Motoko LTS rootfs（arm64, noble）   │
│                  ├─ bash + coreutils + 178 项基准命令│
│                  ├─ apt → ports.ubuntu.com          │
│                  └─ /usr/bin/motoko（发行版 CLI）    │
└────────────────────────────────────────────────────┘
          共享宿主 Android/Linux 内核（不随镜像分发）
```

- 指令**不经过模拟**：设备是 arm64，rootfs 也是 arm64，proot 只做路径与凭据翻译。
- 因此在手机上，`git clone`、`apt` 安装、大批文件操作都是原生速度，开销主要来自 ptrace 系统调用拦截（约 3%–10%）；需要编译时装上 `build-essential` 同样是原生编译。

## 2. 启动链路

1. Termux 里执行 `motoko`（`android/termux-launcher.sh`，安装到 `$PREFIX/bin/motoko`）。
2. 启动器计算 proot 参数：
   | 参数 | 作用 |
   |---|---|
   | `-0` | 伪 root：`id -u` 返回 0，apt/dpkg 才能工作 |
   | `--link2symlink` | 安卓文件系统不支持某些硬链接，用符号链接兜底（Termux 版 proot 支持时自动加） |
   | `-b /dev -b /proc -b /sys` | 设备、进程、内核信息 |
   | `-b /storage/emulated/0:/sdcard` | 安卓共享存储（相册、下载、微信文件都在这） |
   | `-b $HOME` | Termux 家目录，方便与手机侧文件互传 |
   | `-b $PREFIX/etc/resolv.conf:/etc/resolv.conf` | 安卓上 `/etc/resolv.conf` 常为空，借用 Termux 的 DNS 配置 |
   | `-w /root` | 登录后落在 root 家目录 |
3. 进入 rootfs 后，`/etc/profile.d/00-motoko.sh` 设置 `PATH`、别名、首次登录打印 motd。
4. 带参数时（`motoko info`）直接转给 rootfs 内的 `/usr/bin/motoko`。

## 3. 与 Ubuntu 24.04 LTS 的关系

| 维度 | Ubuntu 24.04 LTS | Motoko LTS 1.8 (lean) |
|---|---|---|
| 用户态来源 | 官方 arm64 仓库 | 同一仓库（noble / noble-updates / noble-security） |
| 组装方式 | 官方预构建 rootfs | **自研 bootstrap**：只从仓库取 deb，自行解包、建 dpkg 库、生成 /etc 骨架 |
| 包管理器 | apt 2.7 / dpkg 1.22 | 相同，未替换 |
| ABI | glibc 2.39 | 相同 |
| 发行版标识 | `ID=ubuntu` | `ID=motoko`，`ID_LIKE="ubuntu debian"`，`UBUNTU_CODENAME=noble` |
| 内核 | 自带 6.8 | 使用宿主 Android 内核 |
| init | systemd | 无（proot 无 PID 1） |
| 默认命令集 | base 镜像 409 个可执行文件 | 补齐到完整命令行（见 `parity.md`） |

**刻意不做的事**：不替换 libc、不改 apt 仓库地址、不重打 Debian 包。这样 Ubuntu 的生态（PPA 之外的官方包、`pip`、`npm`、`cargo` 的预编译产物）都能直接用。

## 4. 身份与权限模型

- 镜像内默认以 **伪 root（uid 0）** 登录，这是 apt 安装所必需的。
- proot 的 `-0` 只改变“看起来的 uid”，**不会真的获得内核权限**：`mount`、`insmod`、`iptables`、低端口监听仍然不可用。
- 因此 Motoko LTS 的定位是“开发与命令行环境”，不是“把手机变成服务器”。

## 5. 文件系统布局

| 路径 | 说明 |
|---|---|
| `~/.motoko/rootfs` | 发行版根文件系统（可整体备份/迁移） |
| `/sdcard` | 安卓共享存储，读写受 Android 存储权限约束 |
| `/root` | 发行版内家目录（默认登录目录） |
| `/usr/lib/motoko/command-manifest.txt` | 构建时生成的命令总清单 |
| `/usr/lib/motoko/packages.txt` | 已安装包与版本快照 |
| `/etc/motoko/motoko.conf` | 发行版元数据（版本、底座、构建时间） |

## 6. 已知约束与原因

| 约束 | 原因 | 缓解 |
|---|---|---|
| 无 systemd | 无 PID 1，proot 不支持 cgroup | 用 `tmux`、`supervisord`、`runit` |
| `ping` 需非特权 | 无 `CAP_NET_RAW` | 安装时设置 `net.ipv4.ping_group_range` 不可行，改用 `ping -c` 的 unprivileged 模式；镜像内 `iputils-ping` 已可用 |
| 不能 `mount` | 无 `CAP_SYS_ADMIN` | 需要挂载时在 Termux 外层用 `termux-storage` 或 root 设备 |
| `ptrace` 受限 | Android SELinux | `gdb` 只能调试自身子进程；`strace` 可用（proot 内嵌套 ptrace 部分场景受限） |
| 首次 apt 较慢 | 需 `apt update` 拉索引 | 镜像内已保留索引缓存，通常可直接装包 |

## 7. 安全模型

- 发行版运行在 Termux 应用沙箱内，权限不超过 Termux 本身。
- 伪 root 不等于系统 root：即使镜像内 `rm -rf /`，破坏范围也止于 `~/.motoko/rootfs`。
- 安装器强制 SHA256 校验；构建脚本对 Ubuntu base 同样做 `sha256sum -c`。
- 镜像不含任何预置账号、密钥或后门脚本；`packages.txt` 可逐项审计来源。
