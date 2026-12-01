#!/bin/sh
set -eu
KVER=6.12.63
ROOT=$(cd "$(dirname "$0")/.." && pwd)
K=$ROOT/.build/kernel/linux
[ -d "$K" ] || { echo "缺少 $K；先解压 linux-$KVER.tar.xz"; exit 1; }
make -C "$K" ARCH=x86_64 tinyconfig
"$K/scripts/config" --file "$K/.config" \
  --enable 64BIT --enable PRINTK --enable BLK_DEV_INITRD --enable RD_GZIP \
  --enable SERIAL_8250 --enable SERIAL_8250_CONSOLE --enable TTY \
  --enable PROC_FS --enable SYSFS --enable DEVTMPFS --enable DEVTMPFS_MOUNT \
  --enable BINFMT_ELF --enable BINFMT_SCRIPT --enable TMPFS --enable EXT4_FS \
  --enable BLK_DEV --enable ATA --enable ATA_PIIX --enable VIRTIO_MENU --enable VIRTIO \
  --enable VIRTIO_PCI --enable VIRTIO_BLK --enable VIRTIO_NET --enable PCI --enable NET \
  --enable UNIX --enable PACKET --disable MODULES --enable MULTIUSER \
  --enable NET_9P --enable NET_9P_VIRTIO --enable 9P_FS --enable 9P_FS_POSIX_ACL
make -C "$K" ARCH=x86_64 olddefconfig
make -C "$K" ARCH=x86_64 -j"$(nproc)" bzImage
mkdir -p "$ROOT/kernel-build/x86_64"
cp "$K/arch/x86/boot/bzImage" "$ROOT/kernel-build/x86_64/bzImage"
cp "$K/.config" "$ROOT/kernel-build/x86_64/config"
