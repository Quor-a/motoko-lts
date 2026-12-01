# 用户空间本身 = 完整 Linux 虚拟环境

不是 Android 虚拟环境，不是多空间，也不是 AndVM 的复制。

当前发行只有一层：**proot 用户空间**，共享 Android 内核的 Linux 用户态（下表）。5.5.7 起 **VM/QEMU 层已移除**：APK 不再包含 QEMU、guest kernel 或 initramfs，终端页不再有 `vm` 命令。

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

## 边界

- proot 层共享 Android 内核，不做 PID/net/mount namespace；没有独立 guest 内核。
- VM/QEMU 已从产品移除，不是隐藏开关；旧版本安装残留的 `vm` 目录可以删除。
- 不能运行 Android framework/APK；不是 Android 虚拟环境。
- AndVM 仅作为技术架构样本审计，未复制、未重打包。
