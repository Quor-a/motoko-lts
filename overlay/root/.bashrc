# Motoko LTS：交互 bash 统一入口
# Debian 系 bash 自带 SYS_BASHRC 会读 /etc/bash.bashrc；Alpine 的 bash 不会，
# 因此这里显式加载，保证三种底座的交互体验一致。
[ -r /etc/bash.bashrc ] && . /etc/bash.bashrc
