# Motoko vspace：用户空间的多空间能力

`vspace` 不是 Android 虚拟机，也不是 hypervisor。它是 Motoko 用户空间里的
“多空间隔离层”：每个空间拥有自己的 rootfs、`/data`、`/root`、`/tmp`、虚拟设备
配置和快照。

## 命令

```bash
motoko vspace create work
motoko vspace list
motoko vspace status work
motoko vspace enter work
motoko vspace enter work -- ls -l /data
motoko vspace snapshot work
motoko vspace restore work snapshot-20261201-131500.tar.gz
motoko vspace device work camera virtual
motoko vspace remove work --yes
```

## 布局

```text
/data/vspace/<name>/
├── rootfs/                复制自当前 Motoko rootfs
├── data/                  绑定为该空间的 /data
├── home/                  绑定为该空间的 /root
├── tmp/                   绑定为该空间的 /tmp
├── config/
├── devices/devices.conf   虚拟设备映射
├── snapshots/             data/home/config/devices 快照
├── logs/
└── meta
```

## 进入方式

`motoko vspace enter` 在 Motoko 里启动嵌套 proot：

- 外层是 Motoko 主 proot；
- 内层 `-r /data/vspace/<name>/rootfs`；
- `data`、`home`、`tmp` 分别绑定到空间自己的目录；
- 空间内 `/data`、`/root`、`/tmp` 与主空间隔离。

因此它是**用户态进程/数据隔离**，不是 Android GSI 虚拟机。每个空间仍共享
Android 内核，不能运行 Android framework APK，也不接管内核 SELinux。

## 虚拟设备

`devices.conf` 是空间级设备映射描述：

```text
camera=virtual
microphone=virtual
gps=virtual
wifi=virtual
bluetooth=virtual
battery=host
sensors=host
vibrator=host
```

它是 Motoko 自己的设备能力面，当前是配置/描述层，不会伪造 Android 内核设备节点；
后续可以在 HAL bridge 层把 `virtual` 接到 Motoko 自己的 provider。

## 快照

`snapshot` 打包 `data/home/config/devices`，不复制 50MB rootfs，因此快照轻量。
`restore` 会替换这些目录再解包。
