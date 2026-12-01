# Motoko LTS

**一个系统，一个 shell，一个包管理器。**

Motoko LTS 是跑在 Android 上的 Linux 用户态：主 rootfs 是自研组装（`motoko-lts/overlay-motoko`），默认 shell 是 `msh`，系统包管理器是 `motoko pkg`。Ubuntu / Debian / Alpine 只作为兼容格式存在，不改变 `/etc/os-release`、默认 shell 或包管理器。


## 最新包与 AI 技能

- APK：`MoAgent 5.3.2`（`android-app`，聊天 `terminal_exec` 走 Motoko rootfs/proot/msh）
- rootfs：`5.7`，x86_64 / arm64 两套资产
- AI 技能：`skills/motoko-lts/SKILL.md`，APK 内同步为 `assets/skills/motoko-lts/SKILL.md`，运行时注入 system prompt
- 完整命令查询：`motoko help`、`motoko help all`、`motoko help pkg|compat|kernel|shell`

## 运行形态

- Android 应用内通过 proot 启动，不需要 root、不刷机、不替换 Android 内核。
- `msh` 是默认入口，`/bin/sh` 指向 `msh`；`/bin/bash` 是兼容 shell，不是系统本体。
- `motoko pkg` 管理原生 `.mpk`；`.deb` / `.apk` 走兼容安装域 `/opt/compat`，可选调用 glibc 兼容运行库执行外部二进制。
- `/sdcard` 与 Android 共享存储互通。
- `/data` 是 Motoko 自己的用户空间数据分区：由 Android 应用私有目录绑定进 proot，独立于 rootfs 升级；不是 Android 系统的 `/data`。
- Motoko SELinux 是用户空间策略/工具兼容层：`getenforce`、`setenforce`、`sestatus`、`chcon`、`restorecon`、`ls -Z`、`id -Z`、`runcon`；策略和标签在 `/data/motoko/security`，不读写 Android 系统 SELinux。
- Motoko 用户空间本身是一个完整的用户态虚拟环境：`/sys`、`/dev`、`/run`、`/storage`、`/etc/motoko/network` 由 Motoko 自己的虚拟树提供；`/proc` 仍是共享内核视图。不是 Android GSI 虚拟机，也不创建多空间。

## 兼容层

| 能力 | 位置 | 命令 |
|---|---|---|
| Debian/Ubuntu `.deb` | `/opt/compat/deb/root` | `motoko compat deb install <file.deb>` |
| Debian 命令运行 | 同上 | `motoko compat deb run <命令> [参数]` |
| Alpine `.apk` | `/opt/compat/apk/root` | `motoko compat apk install <file.apk>` |
| glibc 运行库 | `/opt/compat/glibc/<arch>` | `motoko compat glibc run <二进制> [参数]` |
| glibc 自检 | 同上 | `motoko compat glibc selftest` |

glibc 兼容层自带 loader、libc、libm、libpthread、libdl、librt、libresolv、libutil、libanl、libgcc_s 等，只服务外部二进制；Motoko 自身仍使用自己的用户态。

## MoKernel

`mmk` 是 Motoko 的**用户态 ELF cell runner**，不是 Linux 内核，也不冒充内核：

- 解析 ELF64 `PT_LOAD`，`mmap` 映像，复制文件内容并清 BSS。
- 应用 `R_X86_64_RELATIVE` / `R_AARCH64_RELATIVE`、`IRELATIVE`、`RELR` 重定位。
- 构造 `argc / argv / envp / auxv` 初始栈，设置入口寄存器后直接 `jmp` 到 ELF entry，不调用 `execve`。
- 支持静态 `ET_EXEC` 与 static-pie `ET_DYN`；带 `PT_INTERP` 的动态 ELF 会明确拒绝并提示走 `motoko compat glibc run`。
- 运行在应用 UID 下，不需要 root；syscall 仍由 Android 内核执行，不提供内核虚拟化。

```bash
motoko kernel status
motoko kernel test
motoko kernel run /opt/compat/mokernel/hello-static
motoko run <静态ELF> [参数]
```

## 常用命令

```bash
motoko info
motoko doctor
motoko pkg update / search / install / list / remove
motoko compat status
motoko compat deb list
motoko compat deb run glibc-demo
motoko compat glibc status / selftest / run
motoko kernel status / test / run
motoko shell
motoko data status / init / path / layout / usage
motoko venv status / doctor / mounts / devices / repair
motoko selinux status / getenforce / setenforce / check / audit
```

## 用户空间虚拟环境

用户空间本身就是虚拟环境，不再创建 `vspace` 子空间：

- `/sys`：Motoko 生成的虚拟 sysfs（kernel、cpu online、lo、cgroup、block），不读 Android `/sys`。
- `/dev`：Motoko 虚拟 `/dev` 目录；`null/zero/full/random/urandom/tty/pts/shm` 等真实设备节点由 proot 覆盖绑定；`camera/microphone/gps/wifi/bluetooth` 是 Motoko 设备描述。
- `/run`、`/storage`、`/etc/motoko/network`：独立目录。
- `/proc`：共享 Android 内核。proot 不虚拟 syscall，这一层保持真实内核视图；真实 `/sys` 放在 `/host-sys`，供硬件排查。
- `/system`、`/vendor`、`/odm`、`/product`、`/system_ext`、`/apex`：Android 只读绑定，仅提供运行库/兼容树，不改变 Motoko 身份。

```bash
motoko venv status
motoko venv doctor
motoko venv mounts
motoko venv devices
motoko venv repair
motoko venv reset --yes
```

边界：这是用户态虚拟环境，不是 Android 虚拟机，也不是 AndVM 的复制；没有 gVisor，没有 GSI，不能安装/运行 Android APK。

## 用户空间 /data 与 SELinux

`/data` 由 App 私有目录 `filesDir/motoko/data` 绑定到 proot 内的 `/data`，布局为
`motoko/`、`app/`、`local/tmp/`、`media/0/`、`system/`。清除 Android 应用数据会删除它；
普通 APK 升级、rootfs 覆盖不会。

SELinux 层在 `overlay-motoko/etc/selinux` 提供 `motoko` 策略、路径上下文和 allow 规则；
运行状态、虚拟文件标签、审计日志在 `/data/motoko/security`。它提供标准 SELinux 命令面，
但不接管 Android 内核 LSM：无 root 应用无法把自己的策略加载进内核，实际文件访问仍由
Android UID + proot 约束。详见 `docs/data-selinux.md`。

## 源码布局

- `android-app/`：Android 应用（终端、Agent 聊天、rootfs 解包、proot 启动）。
- `overlay-motoko/`：Motoko 用户态身份、`motoko` CLI、`msh`、兼容命令入口。
- `kernel/`：MoKernel `mmk` 与静态测试程序。
- `.build/glibc-compat/`：glibc 兼容树（构建产物）。
- `.build/motoko-x86/rootfs`、`.build/alpine/rootfs`：x86_64 与 aarch64 rootfs 构建目录。

## 构建

APK：

```bash
cd android-app
JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64 \
ANDROID_SDK_ROOT=/home/user/android-sdk ./build-apk.sh
```

rootfs 资产由 `.build/<arch>/rootfs` 打包为 `android-app/app/src/main/assets/motoko-rootfs-<arch>.tar.xz`；应用首次启动按 ABI 选择资产并解包。

## 边界

- 无 root 的 Android 不能安装或替换 Linux 内核；`mmk` 是用户态执行器，不是内核。
- `msh` 目前是 Motoko 入口层，交互解析仍借 bash；不是从零实现的 shell parser。
- `.deb` / `.apk` 兼容安装不替代 `motoko pkg`；兼容域里的二进制需要 glibc 时，显式通过 `motoko compat glibc run` 执行。
