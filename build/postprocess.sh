#!/bin/bash
# postprocess.sh — 离线装包后的必要修补（等价于各包 postinst 的关键副作用）
# 用法：postprocess.sh <rootfs>
set -euo pipefail
R="${1:?用法: postprocess.sh <rootfs>}"

# 1) CA 证书束：ca-certificates 的 postinst 会生成 /etc/ssl/certs/ca-certificates.crt
if [ -d "$R/usr/share/ca-certificates/mozilla" ]; then
  mkdir -p "$R/etc/ssl/certs"
  cat "$R"/usr/share/ca-certificates/mozilla/*.crt > "$R/etc/ssl/certs/ca-certificates.crt"
  echo "证书束：$(grep -c 'BEGIN CERTIFICATE' "$R/etc/ssl/certs/ca-certificates.crt") 张"
fi

# 2) 时区：tzdata 的 postinst 会写 /etc/localtime
if [ -f "$R/usr/share/zoneinfo/Asia/Shanghai" ]; then
  ln -sf /usr/share/zoneinfo/Asia/Shanghai "$R/etc/localtime"
  echo "时区：Asia/Shanghai"
fi

# 3) update-alternatives 的关键链接（离线装包不会自动创建）
mk() { [ -e "$R/usr/bin/$2" ] || ln -sf "$1" "$R/usr/bin/$2"; }
[ -e "$R/usr/bin/vim.basic" ] && { mk vim.basic vim; mk vim vi; mk vim view; mk vim vimdiff; }
[ -e "$R/usr/bin/vim.tiny" ] && { mk vim.tiny vim; mk vim.tiny vi; mk vim.tiny view; mk vim.tiny vimdiff; }
[ -e "$R/usr/bin/gcc" ] && { mk gcc cc; }
[ -e "$R/usr/bin/g++" ] && { mk g++ c++; }
[ -e "$R/usr/bin/nc.openbsd" ] && mk nc.openbsd nc
[ -e "$R/usr/bin/mawk" ] && { mk mawk awk; mk mawk nawk; }
[ -e "$R/usr/bin/telnet.netkit" ] && mk telnet.netkit telnet
[ -e "$R/usr/bin/inetutils-telnet" ] && mk inetutils-telnet telnet
[ -e "$R/usr/bin/traceroute.db" ] && mk traceroute.db traceroute
[ -e "$R/usr/bin/fdfind" ] && mk fdfind fd
[ -e "$R/usr/bin/python3" ] && mk python3 python
[ -e "$R/usr/bin/pip3" ] && mk pip3 pip

# 4) merged-usr：离线解包会把 /bin、/sbin 软链实体化，恢复成软链
for d in bin sbin; do
  [ -L "$R/$d" ] && continue
  [ -d "$R/$d" ] || continue
  for f in "$R/$d"/*; do
    [ -e "$f" ] || continue
    n="$(basename "$f")"
    if [ ! -e "$R/usr/$d/$n" ]; then mv "$f" "$R/usr/$d/$n"
    elif cmp -s "$f" "$R/usr/$d/$n"; then rm -f "$f"; fi
  done
  rm -rf "$R/$d"; ln -sfn "usr/$d" "$R/$d"
done


# 6) apt 归档密钥：Debian 12 的 debian-archive-keyring 装的是 .asc，
#    精简镜像没有 gnupg/gpg，apt 会退回 apt-key 而失败；换成同目录下的二进制 .gpg
if [ -d "$R/etc/apt/trusted.gpg.d" ]; then
  for a in "$R"/etc/apt/trusted.gpg.d/*.asc; do
    [ -e "$a" ] || continue
    b="$(basename "$a" .asc)"
    if [ -f "$R/usr/share/keyrings/$b.gpg" ]; then
      rm -f "$a"; cp "$R/usr/share/keyrings/$b.gpg" "$R/etc/apt/trusted.gpg.d/$b.gpg"
    fi
  done
fi
# 5) man-db 缓存目录（mandb 索引留到设备首启再建，不影响 man 单页查询）
mkdir -p "$R/var/cache/man/local" "$R/var/cache/man/fsstnd"

echo "后处理完成"
