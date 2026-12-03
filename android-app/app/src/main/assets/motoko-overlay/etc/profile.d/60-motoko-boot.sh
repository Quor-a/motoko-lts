# Motoko LTS：登录时确保 init（moinit）在运行。
# 幂等：已有实例时 boot 立即返回；MOTOKO_NO_BOOT=1 可关闭。
if [ -x /usr/bin/motoko ] && [ -z "${MOTOKO_NO_BOOT:-}" ]; then
    /usr/bin/motoko boot >/dev/null 2>&1
fi
