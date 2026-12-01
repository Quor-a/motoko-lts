# 用户空间完整虚拟环境

不是 Android 虚拟机，也不是多空间。当前 Motoko 用户空间本身就是虚拟环境。

## 系统树

| 路径 | 来源 | 说明 |
|---|---|---|
| `/sys` | `/data/motoko/venv/sys` | Motoko 虚拟 sysfs：kernel、CPU online、lo、cgroup、block |
| `/dev` | `/data/motoko/venv/dev` | 虚拟设备目录；真实节点覆盖绑定 |
| `/run` | `/data/motoko/venv/run` | 独立运行目录 |
| `/storage` | `/data/motoko/venv/storage` | 虚拟存储根 |
| `/etc/motoko/network` | `/data/motoko/venv/network` | 独立网络配置 |
| `/proc` | Android 内核 | 共享视图；proot 不虚拟 syscall |
| `/data` | App 私有 `filesDir/motoko/data` | 独立用户数据 |
| `/system` 等 | Android 只读 | 仅运行库/兼容树 |

## `/dev`

- 占位文件由 Bootstrap 创建：`null zero full random urandom tty console ptmx binder hwbinder vndbinder ashmem`。
- ShellRunner 用 proot 把真实设备节点覆盖到这些路径；`pts`、`shm`、`socket` 绑定真实目录。
- `camera microphone gps wifi bluetooth` 是 Motoko 设备描述文件，不是 Android 相机/麦克风直通。
- `/dev/fd`、`stdin`、`stdout`、`stderr` 指向 `/proc/self/fd`。

## 和 AndVM 的关系

AndVM 只作为技术架构样本审计，不复刻、不重打包、不把它的 gVisor/GSI 当作 Motoko 底座。

## 边界

- 共享 Android 内核，没有 PID/net namespace，没有内核 SELinux。
- 不能运行 Android framework/APK；不是 Android 虚拟环境。
- `/proc` 是真实内核视图；虚拟化的只是 Motoko 自己的 `/sys`、`/dev`、`/run`、`/storage` 和网络配置。
