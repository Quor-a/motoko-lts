# Motoko LTS 默认 shell 环境
export MOTOKO_HOME=/usr/lib/motoko
export MOTOKO_VERSION="$(sed -n 's/^MOTOKO_VERSION="\(.*\)"/\1/p' /etc/motoko/motoko.conf 2>/dev/null)"
[ -r "$MOTOKO_HOME/command-manifest.txt" ] && export MOTOKO_COMMANDS="$(wc -l < "$MOTOKO_HOME/command-manifest.txt" | tr -d ' ')"

case ":$PATH:" in
  *:/usr/local/sbin:*) ;;
  *) PATH="/usr/local/sbin:/usr/local/bin:$PATH" ;;
esac
export PATH

alias ll='ls -alF'
alias la='ls -A'
alias l='ls -CF'
alias grep='grep --color=auto'
alias df='df -h'
alias free='free -h'
alias du='du -h'
alias ..='cd ..'
alias ...='cd ../..'

# 登录 shell 的补全（非登录交互 shell 由 /etc/bash.bashrc 处理）
if [ -n "${BASH_VERSION:-}" ] && [ -n "$PS1" ] && ! shopt -oq posix 2>/dev/null; then
  if [ -f /usr/share/bash-completion/bash_completion ]; then
    . /usr/share/bash-completion/bash_completion
  fi
fi

if [ -n "$PS1" ] && [ -z "$MOTOKO_MOTD_SHOWN" ] && [ -r /etc/motoko/motd ]; then
  cat /etc/motoko/motd
  export MOTOKO_MOTD_SHOWN=1
fi
