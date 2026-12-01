# 用户空间本身 = 完整 Linux 虚拟环境

不是 Android 虚拟环境，不是多空间，也不是 AndVM 的复制。Motoko 用户空间有两层：

- **默认 proot 层**：共享 Android 内核的完整 Linux 用户态（下表）。
- **VM 层（5.4.0）**：`vm` 命令启动真实 guest Linux 内核。内置 QEMU TCG，aarch64 与 x86_64 两套 kernel + 独立 initramfs；rootfs 与 `/data` 通过 virtio-9p 共享，仍然是 Motoko 自己的 rootfs 和 app-private `/data`，不碰 Android 系统 `/data`。

## 组成

| 项 | 说明 |
|---|---|
| rootfs | `/`，proot 路径/uid 映射；独立于 Android 系统 |
| `/proc` | 真实 Linux 内核视图；共享 Android 内核 |
| `/sys` | 真实 sysfs |
| `/dev` | 真实设备节点 |
| `/data` | App 私有 `filesDir/motoko/data`，绑定为 Motoko 的 `/data` |
| `/root` | Motoko 独立 home |
| `/tmp` | Motoko 独立临时目录 |
| `/system` 等 | Android 只读绑定，只提供运行库/兼容树 |
| shell | `msh`，`/bin/sh` 同一入口 |
| 包管理 | `motoko pkg`；`.deb` / `.apk` 只是兼容格式 |

## 命令

```bash
motoko linux status
motoko linux doctor
motoko linux init
motoko linux mounts
motoko linux kernel
```

`linux init` 补齐标准目录（`/etc`、`/var`、`/run`、`/home`、`/srv`、`/mnt`、`/media`、`/opt`、`/usr/local`），并写 `/etc/motoko/linux.conf`；不覆盖已有文件。

## VM 层

终端里执行：

```bash
vm              # 默认 aarch64 guest
vm x86_64       # x86_64 guest
```

首次启动会从 APK assets 安装 QEMU 运行层（约 90 MB），之后直接启动。guest 内是独立 Linux 内核、独立 `/proc` `/sys` `/dev`，rootfs 来自 Motoko 现有 rootfs，`/data` 来自 app-private `filesDir/motoko/data`。

内核源码与独立镜像在 `kernel-build/`；`kernel-build/aarch64/Image`、`kernel-build/x86_64/bzImage` 均已在宿主机 QEMU 下验证启动，能通过 virtio-9p 进入 Motoko shell。

APK 内的 QEMU 运行层使用 Android/bionic 构建的 Termux 包；宿主机验证的是 guest 内核和 9p rootfs，不是 Android 真机内的 QEMU 进程。构建机没有 KVM，也没有可用的 arm64 Android 模拟器，因此 Android 运行时需要安装 APK 后在设备上确认。

## 边界

- proot 层共享 Android 内核，不做 PID/net/mount namespace；VM 层才使用 guest 内核。
- VM 层是 QEMU TCG 软件虚拟化，不是 KVM/AVF 硬件加速；性能低于原生。
- 不能运行 Android framework/APK；不是 Android 虚拟环境。
- AndVM 仅作为技术架构样本审计，未复制、未重打包。
