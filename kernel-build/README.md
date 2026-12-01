# Motoko 用户空间内核（aarch64 / x86_64）

两套真实 Linux 内核镜像，基于 Linux `6.12.63`，各自带独立的 busybox initramfs：

| 目标 | 产物 | 启动方式 |
|---|---|---|
| x86_64 | `x86_64/bzImage` | QEMU `-kernel` |
| aarch64 | `aarch64/Image` / `aarch64/Image.gz` | QEMU `virt` `-kernel` |

## 已做验证

- x86_64：`bzImage` 在 QEMU `-nographic` 下启动，内核打印 `Linux 6.12.63 ... x86_64`，initramfs 执行到 `X86_OK`。
- aarch64：`Image` 在 QEMU `virt` 下启动，内核打印 `Linux 6.12.63 ... aarch64`，initramfs 执行到 `ARM64_OK`。
- 两套都用独立 initramfs 跑通了串口、`/proc`、`/sys`、`/dev` 和 busybox；不是只在宿主机“编译通过”。
- 额外验证：两套内核都用 `virtio-9p` 挂载 Motoko rootfs 与独立 `/data`，启动到 Motoko shell；这是 APK 内 `vm` 命令使用的同一启动路径。

## 这不是 proot

内核不能在 proot 用户空间里直接启动。proot 只做路径/uid 映射，不提供 CPU 虚拟化、KVM 或 guest 内核。两套内核需要 QEMU/TCG（或在支持 AVF 的设备上用 AVF）承载；它们属于虚拟机层，不是当前 APK 的 `msh` 进程。

## 构建

```bash
./build-x86_64.sh
./build-aarch64.sh
```

两套都走最小可启动配置（tinyconfig + 串口/initramfs/ELF/devtmpfs/virtio-9p），不是完整 defconfig；aarch64 用 Android NDK 的 clang/LLVM。需要 `bc bison flex libssl-dev libelf-dev cpio`。

## 启动

```bash
./boot-x86_64.sh
./boot-aarch64.sh
```

两个脚本都需要宿主机有 `qemu-system-x86_64` / `qemu-system-aarch64`。在 Android APK 内运行还需要把 QEMU 一起打包，当前 APK 没有做这一步。

## 目录

```text
kernel-build/
├── x86_64/{bzImage,config,initramfs.cpio.gz}
├── aarch64/{Image,Image.gz,config,initramfs.cpio.gz}
├── build-x86_64.sh
├── build-aarch64.sh
├── boot-x86_64.sh
├── boot-aarch64.sh
└── COPYING
```
