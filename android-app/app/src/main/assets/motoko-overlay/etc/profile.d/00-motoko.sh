# Motoko LTS 登录环境
[ -n "${MOTOKO_SHELL:-}" ] || export MOTOKO_SHELL=1
export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
[ -r /etc/motoko/motd ] && [ -t 1 ] && cat /etc/motoko/motd
