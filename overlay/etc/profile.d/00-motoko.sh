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

if [ -n "$PS1" ] && [ -z "$MOTOKO_MOTD_SHOWN" ] && [ -r /etc/motoko/motd ]; then
  cat /etc/motoko/motd
  export MOTOKO_MOTD_SHOWN=1
fi
