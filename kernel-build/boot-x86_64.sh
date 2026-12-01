#!/bin/sh
set -eu
cd "$(dirname "$0")"
exec qemu-system-x86_64 \
  -kernel x86_64/bzImage \
  -initrd x86_64/initramfs.cpio.gz \
  -nographic -m 512 \
  -append 'console=ttyS0 rdinit=/init panic=1'
