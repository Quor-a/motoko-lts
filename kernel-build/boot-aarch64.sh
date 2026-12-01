#!/bin/sh
set -eu
cd "$(dirname "$0")"
exec qemu-system-aarch64 \
  -M virt -cpu max -kernel aarch64/Image.gz \
  -initrd aarch64/initramfs.cpio.gz \
  -nographic -m 512 \
  -append 'console=ttyAMA0 earlycon=pl011,0x9000000 rdinit=/init panic=1'
