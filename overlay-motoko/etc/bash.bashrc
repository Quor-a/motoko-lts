# bash 是 Motoko 的兼容 shell；交互默认仍由 msh 进入。
[ -t 1 ] || return 0
PS1='\[\e[38;5;179m\]motoko(bash)\[\e[0m\]:\[\e[38;5;110m\]\w\[\e[0m\] \$ '
