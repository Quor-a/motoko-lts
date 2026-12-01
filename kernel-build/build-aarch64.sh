#!/bin/sh
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
K=$ROOT/.build/kernel/linux
NDK=${ANDROID_NDK:-/home/user/android-sdk/ndk/29.0.14206865}
PATH="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin:$PATH"
export PATH
[ -d "$K" ] || { echo "缺少 $K；先解压 linux-6.12.63.tar.xz"; exit 1; }

# 最小可启动配置：串口、initramfs、ELF、devtmpfs 即可；
# 不用 arm64 defconfig，避免编进整棵驱动树（构建要 40 分钟以上）。
make -C "$K" ARCH=arm64 LLVM=1 CROSS_COMPILE=aarch64-linux-android21- tinyconfig
"$K/scripts/config" --file "$K/.config" \
  --enable ARM64 --enable PRINTK --enable BLK_DEV_INITRD --enable RD_GZIP \
  --enable TTY --enable SERIAL_AMBA_PL011 --enable SERIAL_AMBA_PL011_CONSOLE \
  --enable PROC_FS --enable SYSFS --enable DEVTMPFS --enable DEVTMPFS_MOUNT \
  --enable BINFMT_ELF --enable BINFMT_SCRIPT --enable TMPFS --enable EXT4_FS \
  --enable BLK_DEV --enable PCI --enable PCI_HOST_GENERIC --enable VIRTIO_MENU \
  --enable VIRTIO --enable VIRTIO_PCI --enable VIRTIO_BLK --enable VIRTIO_NET \
  --enable NET --enable UNIX --enable PACKET --disable MODULES --enable MULTIUSER \
  --enable NET_9P --enable NET_9P_VIRTIO --enable 9P_FS --enable 9P_FS_POSIX_ACL \
  --enable VIRTIO_MMIO
make -C "$K" ARCH=arm64 LLVM=1 CROSS_COMPILE=aarch64-linux-android21- olddefconfig
make -C "$K" ARCH=arm64 LLVM=1 CROSS_COMPILE=aarch64-linux-android21- -j"$(nproc)" Image Image.gz

mkdir -p "$ROOT/kernel-build/aarch64"
cp "$K/arch/arm64/boot/Image" "$ROOT/kernel-build/aarch64/Image"
cp "$K/arch/arm64/boot/Image.gz" "$ROOT/kernel-build/aarch64/Image.gz"
cp "$K/.config" "$ROOT/kernel-build/aarch64/config"
