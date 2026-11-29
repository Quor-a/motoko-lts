# /etc/bash.bashrc — Motoko LTS 系统级交互 bash 配置
# 非交互 shell 直接返回，避免污染脚本环境
[ -z "${PS1:-}" ] && return

# ---------- 历史 ----------
HISTCONTROL=ignoreboth:erasedups
HISTSIZE=5000
HISTFILESIZE=10000
shopt -s histappend checkwinsize

# 多行命令、目录拼写纠错
shopt -s cmdhist lithist cdspell dirspell

# ---------- 提示符 ----------
# 颜色仅在终端支持时启用；MOTOKO_PLAIN_PROMPT=1 可退回纯文本
if [ "${MOTOKO_PLAIN_PROMPT:-0}" = 1 ] || [ "${TERM:-dumb}" = dumb ]; then
  PS1='\u@motoko:\w\$ '
else
  PS1='\[\e[1;32m\]\u@motoko\[\e[0m\]:\[\e[1;34m\]\w\[\e[0m\]\$ '
fi

# 窗口标题（xterm 系）
case "${TERM:-}" in
  xterm*|rxvt*|screen*|tmux*) PS1='\[\e]0;\u@motoko: \w\a\]'"$PS1" ;;
esac

# ---------- 别名 ----------
alias ll='ls -alF'
alias la='ls -A'
alias l='ls -CF'
alias grep='grep --color=auto'
alias df='df -h'
alias free='free -h'
alias du='du -h'
alias ip='ip --color=auto'
alias ..='cd ..'
alias ...='cd ../..'

# ---------- 补全 ----------
if ! shopt -oq posix; then
  if [ -f /usr/share/bash-completion/bash_completion ]; then
    . /usr/share/bash-completion/bash_completion
  elif [ -f /etc/bash_completion ]; then
    . /etc/bash_completion
  fi
fi

# ---------- 交互辅助 ----------
# 命令不存在时给出可执行的安装建议（不依赖 command-not-found 包）
command_not_found_handle() {
  printf 'motoko: 未找到命令 %s\n' "$1" >&2
  if command -v apt-get >/dev/null 2>&1; then
    printf '  可尝试：motoko pkg install <包名>，或 motoko cmd find %s\n' "$1" >&2
  fi
  return 127
}
