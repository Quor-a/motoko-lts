# /etc/bash.bashrc — Motoko LTS 系统级交互 bash 配置
# 非交互 shell 直接返回，避免污染脚本环境
[ -z "${PS1:-}" ] && return

# ---------- 历史 ----------
HISTCONTROL=ignoreboth:erasedups
HISTSIZE=${MOTOKO_HISTSIZE:-5000}
HISTFILESIZE=${MOTOKO_HISTFILESIZE:-10000}
HISTTIMEFORMAT="${HISTTIMEFORMAT:-%F %T }"
shopt -s histappend checkwinsize cmdhist lithist cdspell dirspell globstar

# ---------- 行编辑 / 键位（readline） ----------
if [ -r /etc/motoko/inputrc ]; then
  bind -f /etc/motoko/inputrc 2>/dev/null || true
fi

# ---------- 提示符 ----------
# 颜色仅在终端支持时启用；MOTOKO_PLAIN_PROMPT=1 可退回纯文本
if [ "${MOTOKO_PLAIN_PROMPT:-0}" = 1 ] || [ "${TERM:-dumb}" = dumb ]; then
  MOTOKO_PS1_BASE='\u@motoko:\w'
  MOTOKO_TITLE=0
else
  MOTOKO_PS1_BASE='\[\e[1;32m\]\u@motoko\[\e[0m\]:\[\e[1;34m\]\w\[\e[0m\]'
  MOTOKO_TITLE=1
fi

# 读取当前目录所在 git 仓库的分支（不依赖 git 二进制：直接读 .git/HEAD）
__motoko_git_branch() {
  local d="$PWD" g="" head
  while [ -n "$d" ]; do
    if [ -d "$d/.git" ]; then g="$d/.git"; break; fi
    if [ -f "$d/.git" ]; then
      head=$(sed -n 's/^gitdir: *//p' "$d/.git" 2>/dev/null) && [ -n "$head" ] && { g="$head"; break; }
    fi
    [ "$d" = "/" ] && break
    d="${d%/*}"; [ -z "$d" ] && d="/"
  done
  [ -n "$g" ] || return 0
  head=$(cat "$g/HEAD" 2>/dev/null) || return 0
  case "$head" in
    "ref: refs/heads/"*) printf '%s' "${head#ref: refs/heads/}" ;;
    *) printf '%s' "${head:0:7}" ;;
  esac
}

# 运行中的后台作业数（纯 bash 内建，不 fork）
__motoko_jobs() {
  local -a p
  p=($(jobs -rp 2>/dev/null))
  printf '%s' "${#p[@]}"
}

__motoko_prompt_command() {
  local st=$? gb="" seg="" jn=0 jseg=""
  if [ "${MOTOKO_PROMPT_GIT:-1}" = 1 ]; then gb=$(__motoko_git_branch); fi
  [ -n "$gb" ] && seg="\[\e[1;33m\](${gb})\[\e[0m\]"
  if [ "${MOTOKO_PROMPT_JOBS:-1}" = 1 ]; then
    jn=$(__motoko_jobs)
    [ "${jn:-0}" -gt 0 ] && jseg="\[\e[1;36m\][&${jn}]\[\e[0m\]"
  fi
  if [ "$st" -ne 0 ]; then
    PS1="${MOTOKO_PS1_BASE}${seg}${jseg}\[\e[1;31m\][${st}]\[\e[0m\] \$ "
  else
    PS1="${MOTOKO_PS1_BASE}${seg}${jseg}\$ "
  fi
  [ "$MOTOKO_TITLE" = 1 ] && printf '\033]0;%s@motoko: %s\007' "${USER:-user}" "$PWD" 2>/dev/null
  return 0
}
PROMPT_COMMAND=__motoko_prompt_command

# ---------- 别名 ----------
alias ls='ls --color=auto'
alias ll='ls -alF'
alias la='ls -A'
alias l='ls -CF'
alias grep='grep --color=auto'
alias df='df -h'
alias free='free -h'
alias du='du -h'
alias ip='ip --color=auto'
alias cd='cd -P'
alias ..='cd ..'
alias ...='cd ../..'
alias md='mkdir -p'
alias rd='rmdir'
alias cls='clear'
alias hg='history | grep -i --'
alias j='jobs -l'

# ---------- 交互函数 ----------
# 建目录并进入
mkcd() {
  [ -n "${1:-}" ] || { printf '用法：mkcd <目录>\n' >&2; return 1; }
  mkdir -p -- "$1" && cd -- "$1"
}

# 统一解包入口（按扩展名选择工具，缺工具时明确报错）
extract() {
  local f="${1:-}"
  [ -n "$f" ] || { printf '用法：extract <压缩包>\n' >&2; return 1; }
  [ -f "$f" ] || { printf 'extract: 不是文件：%s\n' "$f" >&2; return 1; }
  case "$f" in
    *.tar.xz|*.txz)   tar -xJf "$f" ;;
    *.tar.gz|*.tgz)   tar -xzf "$f" ;;
    *.tar.bz2|*.tbz2) tar -xjf "$f" ;;
    *.tar.zst|*.tzst) tar --zstd -xf "$f" ;;
    *.tar)            tar -xf "$f" ;;
    *.zip)            command -v unzip >/dev/null || { printf 'extract: 需要 unzip（motoko pkg install unzip）\n' >&2; return 1; }; unzip "$f" ;;
    *.7z)             command -v 7z >/dev/null || { printf 'extract: 需要 7z（motoko pkg install p7zip-full / 7zip）\n' >&2; return 1; }; 7z x "$f" ;;
    *.gz)             gunzip -k "$f" ;;
    *.xz)             unxz -k "$f" ;;
    *.bz2)            bunzip2 -k "$f" ;;
    *) printf 'extract: 不认识的格式：%s\n' "$f" >&2; return 1 ;;
  esac
}

# 查看某命令属于哪个包（apt / apk 各自实现）
pkgof() {
  [ -n "${1:-}" ] || { printf '用法：pkgof <命令或文件>\n' >&2; return 1; }
  local p
  p="$(command -v -- "$1" 2>/dev/null || printf '%s' "$1")"
  if command -v dpkg >/dev/null 2>&1; then
    dpkg -S "$p" 2>/dev/null
  elif command -v apk >/dev/null 2>&1; then
    apk info -W "$p" 2>/dev/null || printf 'apk: 未找到 %s（可 apk info -W <路径>）\n' "$p" >&2
  else
    printf 'pkgof: 当前底座没有 dpkg/apk\n' >&2; return 1
  fi
}

# ---------- 补全 ----------
if ! shopt -oq posix; then
  if [ -f /usr/share/bash-completion/bash_completion ]; then
    . /usr/share/bash-completion/bash_completion
  elif [ -f /etc/bash_completion ]; then
    . /etc/bash_completion
  fi

  _motoko_complete() {
    local cur
    cur="${COMP_WORDS[COMP_CWORD]}"
    local subs="info version doctor cmd pkg net ps port extract backup restore clean storage shell interp help"
    if [ "$COMP_CWORD" -eq 1 ]; then
      COMPREPLY=( $(compgen -W "$subs" -- "$cur") )
      return 0
    fi
    case "${COMP_WORDS[1]}" in
      pkg)
        if [ "$COMP_CWORD" -eq 2 ]; then
          COMPREPLY=( $(compgen -W "update upgrade install remove purge search info installed names reindex list status fix clean autoremove mirror" -- "$cur") )
        elif [ "$COMP_CWORD" -ge 3 ]; then
          case "${COMP_WORDS[2]}" in
            mirror)
              [ "$COMP_CWORD" -eq 3 ] && COMPREPLY=( $(compgen -W "show list test use auto" -- "$cur") ) ;;
            install|remove|purge|info|show|search|names)
              COMPREPLY=( $(compgen -W "$(motoko pkg names "$cur" 2>/dev/null)" -- "$cur") ) ;;
          esac
        fi ;;
      cmd)
        if [ "$COMP_CWORD" -eq 2 ]; then
          COMPREPLY=( $(compgen -W "list find check" -- "$cur") )
        fi ;;
      net)  [ "$COMP_CWORD" -eq 2 ] && COMPREPLY=( $(compgen -W "status dns ping route listen" -- "$cur") ) ;;
      ps)   [ "$COMP_CWORD" -eq 2 ] && COMPREPLY=( $(compgen -W "top tree find kill count" -- "$cur") ) ;;
      port) [ "$COMP_CWORD" -eq 2 ] && COMPREPLY=( $(compgen -W "list check" -- "$cur") ) ;;
    esac
    return 0
  }
  complete -F _motoko_complete motoko 2>/dev/null || true
fi

# ---------- 命令未找到 ----------
# 历史搜索：histgrep <关键词>（不依赖 fzf，大小写不敏感）
histgrep() {
  [ -n "${1:-}" ] || { printf '用法：histgrep <关键词>\n' >&2; return 1; }
  history | grep -i -- "$*"
}

command_not_found_handle() {
  printf 'motoko: 未找到命令 %s\n' "$1" >&2
  [[ "$1" == */* ]] && return 127
  printf '  可尝试：motoko cmd find %s，或用 motoko pkg install <包名> 安装\n' "$1" >&2
  return 127
}
