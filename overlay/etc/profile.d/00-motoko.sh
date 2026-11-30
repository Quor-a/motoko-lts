# Motoko LTS 默认 shell 环境（登录 shell）
export MOTOKO_HOME=/usr/lib/motoko
export MOTOKO_VERSION="$(sed -n 's/^MOTOKO_VERSION="\(.*\)"/\1/p' /etc/motoko/motoko.conf 2>/dev/null)"
[ -r "$MOTOKO_HOME/command-manifest.txt" ] && export MOTOKO_COMMANDS="$(wc -l < "$MOTOKO_HOME/command-manifest.txt" | tr -d ' ')"

case ":$PATH:" in
  *:/opt/alpine/usr/bin:*) ;;
  *) PATH="/usr/local/sbin:/usr/local/bin:/opt/alpine/usr/bin:/opt/alpine/bin:$PATH" ;;
esac
export PATH

# 登录交互 shell：加载统一的 bash 交互层（历史/提示符/别名/函数/补全）
# 非交互脚本（scp/rsync 远端命令等）不加载，避免污染输出。
if [ -n "${BASH_VERSION:-}" ] && [ -n "${PS1:-}" ] && [ -r /etc/bash.bashrc ]; then
  . /etc/bash.bashrc
fi

if [ -n "${PS1:-}" ] && [ -z "$MOTOKO_MOTD_SHOWN" ] && [ -r /etc/motoko/motd ]; then
  cat /etc/motoko/motd
  export MOTOKO_MOTD_SHOWN=1
fi
