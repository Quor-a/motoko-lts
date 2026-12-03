#!/bin/bash
# motoko — Motoko LTS 系统入口
# 主系统只认 Motoko：msh 是默认 shell，motoko pkg 是唯一包管理器。
# apt / dpkg / apk 只作为兼容命令存在，不参与 Motoko 自身系统。
set -uo pipefail

CONF=/etc/motoko/motoko.conf
[ -r "$CONF" ] && . "$CONF"
NAME="${MOTOKO_NAME:-Motoko LTS}"
VERSION="${MOTOKO_VERSION:-1.0}"
CODENAME="${MOTOKO_CODENAME:-aurora}"
BASE="${MOTOKO_BASE_NAME:-Motoko Bootstrap} ${MOTOKO_BASE_VERSION:-1.0}"
ARCH="$(uname -m)"
REPO="${MOTOKO_REPO:-/usr/lib/motoko/repo}"
DB="${MOTOKO_DB:-/var/lib/motoko/native.tsv}"
COMPAT=/opt/compat
export TMPDIR="${TMPDIR:-/tmp}"
[ -d "$TMPDIR" ] || export TMPDIR=/tmp
DATA_CONF=/etc/motoko/data.conf
[ -r "$DATA_CONF" ] && . "$DATA_CONF"
DATA_ROOT="${MOTOKO_DATA_ROOT:-/data}"
LINUX_CONF="${MOTOKO_LINUX_CONF:-/etc/motoko/linux.conf}"

c_bold=$'\033[1m'; c_dim=$'\033[2m'; c_grn=$'\033[32m'; c_red=$'\033[31m'; c_yel=$'\033[33m'; c_off=$'\033[0m'
[ -t 1 ] || { c_bold=; c_dim=; c_grn=; c_red=; c_yel=; c_off=; }
ok()   { printf '  %s✓%s %s\n' "$c_grn" "$c_off" "$*"; }
bad()  { printf '  %s✗%s %s\n' "$c_red" "$c_off" "$*"; }
warn() { printf '  %s!%s %s\n' "$c_yel" "$c_off" "$*"; }

mkdir -p "$REPO" "$(dirname "$DB")" "$COMPAT" 2>/dev/null || true
[ -f "$DB" ] || : > "$DB" 2>/dev/null || true

cmd_info() {
  # 发行版本体开始迁到墨语言：info 由 /usr/lib/motoko/bin/motoko-mo 直接实现，
  # 这段 bash 只作兜底（二进制缺失时仍能出结果，但不再假装两者等价）。
  if [ -x /usr/lib/motoko/bin/motoko-mo ]; then
    exec /usr/lib/motoko/bin/motoko-mo info
  fi
  mkdir -p "$COMPAT/deb/root" "$COMPAT/apk/root" 2>/dev/null || true
  echo "${c_bold}$NAME $VERSION${c_off}  ($CODENAME, lts)"
  echo "  系统本体   : $BASE"
  echo "  运行方式   : proot · 共享 Android 内核（不含内核）"
  echo "  默认 shell : msh（Motoko Shell，/bin/sh 同一入口）"
  echo "  bash 兼容  : /bin/bash（兼容层，不是系统本体）"
  echo "  包管理器   : motoko pkg（原生 .mpk；deb/apk 为兼容格式）"
  echo "  架构       : $ARCH"
  echo "  已装原生包 : $(wc -l < "$DB" 2>/dev/null | tr -d ' ')"
  echo "  兼容层     : deb apk glibc（已启用；外部格式，不是系统本体）"
  echo "  glibc 兼容 : $([ -x /usr/lib/motoko/bin/motoko-compat ] && /usr/lib/motoko/bin/motoko-compat glibc info 2>/dev/null || echo 未启用)"
  echo "  MoKernel   : $([ -x /usr/bin/mmk ] && echo "用户态 ELF 执行器" || echo 未安装)"
  echo "  存储       : $(df -h / 2>/dev/null | awk 'NR==2{print $3"/"$2" ("$5")"}')"
  echo "  用户 /data : $([ -d "$DATA_ROOT" ] && echo "$DATA_ROOT（独立于 rootfs）" || echo 未挂载)"
  echo "  Linux 环境 : 用户空间本身（/proc /sys /dev 共享内核，rootfs 独立）"
  echo "  SELinux    : $(/usr/lib/motoko/bin/motoko-mo selinux getenforce 2>/dev/null || echo 未启用)（Motoko 用户空间策略，不是 Android 系统 SELinux）"
}

cmd_version() {
  echo "$NAME $VERSION ($ARCH, $CODENAME)"
  # rootfs 实际打包版本（由 build/pack-rootfs.sh 写入 /etc/motoko-version）
  if [ -r /etc/motoko-version ]; then
    local rfv bt
    rfv="$(sed -n 's/^ROOTFS_VERSION=//p' /etc/motoko-version)"
    bt="$(sed -n 's/^BUILT_AT=//p' /etc/motoko-version)"
    if [ -n "$rfv" ]; then
      echo "rootfs 版本: $rfv${bt:+  构建: $bt}"
    else
      echo "rootfs 版本: 未标注"
    fi
  else
    echo "rootfs 版本: 未标注（旧镜像或非打包运行）"
  fi
}

deb_find_bin() {
  local name="${1:-}" d
  [ -n "$name" ] || return 1
  case "$name" in
    */*) [ -x "$name" ] && { echo "$name"; return 0; } ;;
  esac
  for d in "$COMPAT/deb/root/usr/bin" "$COMPAT/deb/root/usr/sbin" "$COMPAT/deb/root/bin" "$COMPAT/deb/root/sbin"; do
    [ -x "$d/$name" ] && { echo "$d/$name"; return 0; }
  done
  command -v "$name" 2>/dev/null && return 0
  return 1
}


ensure_mo_exec() {
  local p
  for p in /usr/lib/motoko/bin/motoko-pkg /usr/lib/motoko/bin/motoko-compat /usr/lib/motoko/bin/xzdec /usr/lib/motoko/bin/motoko-mo /usr/lib/motoko/bin/msh-mo /usr/lib/motoko/bin/mouser /usr/lib/motoko/bin/mo2x /usr/lib/motoko/bin/mux; do
    [ -f "$p" ] || continue
    [ -x "$p" ] || chmod 755 "$p" 2>/dev/null || true
  done
}

ensure_tmux_entry() {
  local src=/usr/lib/motoko/bin/tmux-entry
  local w=/usr/local/bin/tmux
  if [ -s "$src" ]; then
    if [ ! -f "$w" ] || [ "$(wc -c < "$w" 2>/dev/null | tr -d ' ')" != "$(wc -c < "$src" | tr -d ' ')" ]; then
      { cp -f "$src" "$w"; } 2>/dev/null && chmod 755 "$w" 2>/dev/null || true
    fi
  fi
  local u=/usr/bin/tmux
  if [ ! -f "$u" ] || ! grep -q 'exec /usr/local/bin/tmux' "$u" 2>/dev/null; then
    { printf '#!/bin/sh\nexec /usr/local/bin/tmux "$@"\n' > "$u"; } 2>/dev/null && chmod 755 "$u" 2>/dev/null || true
  fi
}


cmd_compat() {
  # compat 域已整体迁到墨语言：status/deb/apk/glibc/path 全由 motoko-compat 实现。
  # 这里只做一件事——转发，不再保留任何 bash 版解包/安装逻辑。
  if [ -x /usr/lib/motoko/bin/motoko-compat ]; then
    exec /usr/lib/motoko/bin/motoko-compat "$@"
  fi
  bad "motoko-compat 缺失（/usr/lib/motoko/bin/motoko-compat）"
  return 1
}


cmd_help() {
  local topic="${1:-}"
  case "$topic" in
    linux)
      cmd_linux help ;;
    pkg)
      cat <<'HELP'
motoko pkg — Motoko 原生包管理器（.mpk）
  motoko pkg status                 查看包管理状态
  motoko pkg list                   已安装原生包
  motoko pkg search <关键词>        搜索原生仓库
  motoko pkg info <包>              查看包信息
  motoko pkg install <包|.mpk>      安装原生包
  motoko pkg install <file.deb>     转 deb 兼容安装
  motoko pkg install <file.apk>     转 apk 兼容安装
  motoko pkg remove <包>            移除原生包
  motoko pkg update                 重建仓库索引
  motoko pkg build <目录>           构建 .mpk（manifest + payload/）
  motoko pkg repo                   输出仓库路径
说明：motoko pkg 是 Motoko 自己的包管理器；apt/dpkg/apk 只是兼容入口。
HELP
      ;;
    compat|deb|apk|glibc)
      cat <<'HELP'
motoko compat — 外部格式兼容层（不改变 Motoko 系统身份）
  motoko compat status                         查看兼容层与路径
  motoko compat path [deb|apk|glibc|all]       输出兼容 PATH
  motoko compat deb install <file.deb|目录>    安装 deb（支持多文件/目录）到 /opt/compat/deb/root
  motoko compat deb list                       列出 deb
  motoko compat deb info <包>                  查看 deb
  motoko compat deb remove <包>                移除 deb
  motoko compat deb run <命令> [参数]          用 root 内命令或 glibc loader 运行
  motoko compat apk install <file.apk>         安装 apk 到 /opt/compat/apk/root
  motoko compat apk list [包]                  列出 apk
  motoko compat apk info <包>                  查看 apk
  motoko compat apk remove <包>                移除 apk
  motoko compat glibc status                   查看 glibc 运行库
  motoko compat glibc selftest                 运行 glibc 自检
  motoko compat glibc run <二进制> [参数]      用对应架构 loader 运行 glibc ELF
兼容命令：apt / apt-get / dpkg / dpkg-query / apk
  只处理 .deb/.apk 文件与本地索引，不联网；系统包管理器仍是 motoko pkg。
HELP
      ;;
    kernel|mmk)
      cat <<'HELP'
motoko kernel — MoKernel 用户态 ELF 执行器（不是 Linux 内核）
  motoko kernel status              查看执行器与支持的 ELF
  motoko kernel run <ELF> [参数]    映射 PT_LOAD、重定位并跳转 entry
  motoko kernel test                运行内置静态 ELF 自检
  motoko run <ELF> [参数]           同 kernel run
限制：支持静态 ET_EXEC / static-pie ET_DYN；带 PT_INTERP 的动态 ELF
      请走 motoko compat glibc run。无 root Android 不能替换 Linux 内核。
HELP
      ;;
    data)
      cat <<'HELP'
motoko data — Motoko 用户空间 /data
  motoko data status|init|path|layout|usage
HELP
      ;;
    selinux)
      cat <<'HELP'
motoko selinux — 用户空间 SELinux 兼容层
  motoko selinux status|getenforce|setenforce|mode
  motoko selinux context|label|restorecon|check|policy|audit
说明：策略与标签在 /data/motoko/security；不读写 Android 系统 SELinux。
HELP
      ;;
    shell|msh)
      cat <<'HELP'
Motoko Shell
  msh                    默认交互 shell；/bin/sh -> /usr/bin/msh
  motoko shell           查看 shell 状态
  motoko shell bash      进入 bash 兼容模式（不是系统本体）
  bash -lc '<命令>'      兼容脚本入口；普通任务优先用 msh
HELP
      ;;
    doctor|info|version)
      cat <<'HELP'
系统状态
  motoko info            系统身份、架构、shell、包管理器、glibc、MoKernel、存储
  motoko version         版本与架构
  motoko doctor          自检：ID=motoko、msh、motoko 入口、仓库、glibc、mmk、/sdcard
HELP
      ;;
    all|full|-a|"")
      cat <<'HELP'
Motoko LTS 完整命令查询
系统
  motoko info                         系统身份与状态
  motoko version                      版本、架构、代号
  motoko doctor                       用户态自检
  motoko shell                        查看默认 shell（msh）
  motoko init start [服务表]          后台启动 init 层（默认 /etc/motoko/services.conf）
  motoko init run [服务表]            前台运行（当 PID 1 / 调试用）
  motoko init status                  服务表 + pid/gen/状态 + 存活
  motoko init reload                  增量重载：命令没变的不动，新增启动，缺失停止
  motoko init stop                    优雅停止（SIGTERM 各服务，2s 后 SIGKILL）
  motoko init enable <名> <规格>      写 /etc/motoko/services.d/<名>.conf
  motoko init disable <名>            删该文件
  motoko init list                    列出 services.d 里启用的服务
  motoko init deps                    打印服务依赖（after=）与推导出的启动顺序
  motoko init restart [名|序号...]    重启指定服务；不带参数=全部在跑的重启
  motoko boot [服务表]                幂等开机：init 没跑就拉起（登录 profile 自动调用）
  motoko init logs <名|序号> [行数]   看该服务日志尾部
  motoko service                      墨语言实现的服务视图（pid/gen/状态/存活）
  motoko shell bash                   进入 bash 兼容模式
  motoko data ...                     用户空间 /data：status|init|path|layout|usage
  motoko linux ...                    用户空间 Linux 虚拟环境：status|doctor|init|mounts
  motoko selinux ...                  用户空间 SELinux：status|getenforce|setenforce|check
  motoko help [主题]                  本帮助；主题：pkg compat kernel data linux selinux shell init all

包管理（原生）
  motoko pkg status|list|search|info|install|remove|update|build|repo
  motoko pkg install <file.deb>       转 deb 兼容安装
  motoko pkg install <file.apk>       转 apk 兼容安装

外部格式兼容
  motoko compat status
  motoko compat path [deb|apk|glibc|all]
  motoko compat deb install|list|info|remove|run
  motoko compat apk install|list|info|remove
  motoko compat glibc status|selftest|run
  apt / apt-get / dpkg / dpkg-query / apk   兼容命令（本地文件，不联网）

执行器
  motoko kernel status|run|test
  motoko run <ELF> [参数]             静态 ELF；动态 ELF 用 compat glibc run

常用路径
  /opt/compat/deb/root                deb 兼容根
  /opt/compat/apk/root                apk 兼容根
  /opt/compat/glibc/<arch>            glibc 运行库
  /usr/lib/motoko/repo                原生 .mpk 仓库
  /var/lib/motoko/native.tsv          原生安装数据库

示例
  motoko info
  motoko pkg install /root/demo.mpk
  motoko compat deb install /root/demo.deb && motoko compat deb run demo
  motoko compat apk install /root/demo.apk && apk list
  motoko compat glibc selftest
  motoko kernel test
HELP
      ;;
    *) bad "未知帮助主题：$topic（可选：pkg compat kernel shell all）" ; return 1 ;;
  esac
}

cmd_shell() {
  echo "${c_bold}Motoko Shell${c_off}"
  echo "  默认 shell : $SHELL"
  echo "  /bin/sh    : $(readlink -f /bin/sh 2>/dev/null)"
  echo "  /bin/bash  : $(readlink -f /bin/bash 2>/dev/null) ($(bash --version 2>/dev/null | head -1))"
  echo "  bash 模式  : motoko shell bash（兼容入口）"
  echo "  说明       : msh 是 Motoko 的统一入口；bash 是兼容 shell，不是系统本体"
}

init_pidfile() {
  local f
  for f in /var/run/motoko/init.pid /tmp/motoko/init.pid; do
    [ -r "$f" ] && { echo "$f"; return 0; }
  done
  return 1
}

init_statefile() {
  local f
  for f in /var/run/motoko/sv.tsv /tmp/motoko-sv.tsv; do
    [ -r "$f" ] && { echo "$f"; return 0; }
  done
  return 1
}

init_logdir() {
  if [ -d /var/log/motoko ] && [ -w /var/log/motoko ]; then echo /var/log/motoko; return 0; fi
  if [ -d /tmp/motoko ]; then echo /tmp/motoko; return 0; fi
  return 1
}

cmd_init() {
  # init 层（moinit，墨语言写）：服务表驱动的进程监督 + 控制面。
  local sub="${1:-start}"
  # 控制面已整块迁到墨语言实现（/usr/lib/motoko/bin/motoko-mo）。
  # 这里只做转发：同一份实现，不再 bash/mo 双份逻辑各自漂移。
  case "$sub" in
  status|reload|stop|restart|list|enable|disable|logs|deps)
    if [ -x /usr/lib/motoko/bin/motoko-mo ]; then
      exec /usr/lib/motoko/bin/motoko-mo init "$@"
    fi ;;
  esac
  local bin=/usr/lib/motoko/bin/moinit
  local svcd=/etc/motoko/services.conf
  local pf svc ip i

  case "$sub" in
  status)
    pf="$(init_statefile)" || { warn "没有状态文件（init 还没跑过）"; return 1; }
    ip="$(init_pidfile)" && echo "${c_bold}init${c_off} pid=$(cat "$ip") 状态文件: $pf" || echo "${c_bold}init${c_off} 未运行（读到残留状态文件）"
    printf '%-4s %-8s %-4s %-4s %-20s %s\n' 序 PID GEN 状态 命令 存活
    while IFS=$'\t' read -r idx pid gen st cmd; do
      [ -n "${idx:-}" ] || continue
      local alive=-
      if [ -n "${pid:-}" ] && [ "$pid" -gt 0 ] 2>/dev/null; then
        if kill -0 "$pid" 2>/dev/null; then alive=up; else alive=down; fi
      fi
      printf '%-4s %-8s %-4s %-4s %-20s %s\n' "$idx" "$pid" "$gen" "$st" "$cmd" "$alive"
    done < "$pf"
    return 0 ;;
  reload)
    pf="$(init_pidfile)" || { warn "init 未运行（找不到 init.pid）"; return 1; }
    ip="$(cat "$pf")"
    kill -HUP "$ip" 2>/dev/null || { bad "发送 SIGHUP 失败 (pid $ip)"; return 1; }
    echo "已向 init(pid $ip) 发送 SIGHUP：增量重载（命令没变的服务继续跑）"
    return 0 ;;
  stop)
    pf="$(init_pidfile)" || { warn "init 未运行"; return 0; }
    ip="$(cat "$pf")"
    kill -TERM "$ip" 2>/dev/null || { bad "发送 SIGTERM 失败 (pid $ip)"; return 1; }
    i=0
    while [ "$i" -lt 50 ]; do
      kill -0 "$ip" 2>/dev/null || break
      sleep 0.1; i=$((i+1))
    done
    if kill -0 "$ip" 2>/dev/null; then bad "init 未在 5 秒内退出 (pid $ip)"; return 1; fi
    echo "init 已停止"
    return 0 ;;
  run)
    [ -x "$bin" ] || { bad "moinit 缺失：$bin"; return 1; }
    shift 2>/dev/null || true
    svc="${1:-$svcd}"
    [ -r "$svc" ] || warn "服务表不存在：$svc（init 将空闲待命）"
    echo "${c_bold}Motoko init${c_off}（前台）  服务表: $svc"
    exec "$bin" "$svc" ;;
  enable)
    local nm="${2:-}"
    local spec="${3:-}"
    [ -n "$nm" ] || { bad "用法：motoko init enable <名> \"命令 | 策略 | 延迟\""; return 1; }
    [ -n "$spec" ] || { bad "缺少服务规格，例：motoko init enable mux \"/usr/bin/mux serve | always | 1000\""; return 1; }
    # 规格校验：必须三段「程序 | 策略 | 延迟」，策略为 always/onfail/never，延迟为非负整数
    local nbar="${spec//[^|]/}"
    if [ "${#nbar}" -ne 2 ]; then
      bad "规格必须是三段：程序 | 策略 | 延迟（当前 $(( ${#nbar} + 1 )) 段）"; return 1
    fi
    local s1="${spec%%|*}"
    local rest="${spec#*|}"
    local s2="${rest%%|*}"
    local s3="${rest#*|}"
    s1="$(printf '%s' "$s1" | sed 's/[[:space:]]\{1,\}/ /g; s/^ *//; s/ *$//')"
    s2="$(printf '%s' "$s2" | sed 's/^[[:space:]]*//; s/[[:space:]]*$//')"
    s3="$(printf '%s' "$s3" | sed 's/^[[:space:]]*//; s/[[:space:]]*$//')"
    [ -n "$s1" ] || { bad "第一段（程序）不能为空"; return 1; }
    case "$s2" in
      always|onfail|never) ;;
      *) bad "第二段策略只能是 always / onfail / never（现在是「$s2」）"; return 1 ;;
    esac
    case "$s3" in
      "") s3=0 ;;
      *[!0-9]*) bad "第三段延迟必须是非负整数毫秒（现在是「$s3」）"; return 1 ;;
    esac
    local dd=/etc/motoko/services.d
    mkdir -p "$dd" 2>/dev/null || { bad "无法创建 $dd（需要 root）"; return 1; }
    printf '%s | %s | %s\n' "$s1" "$s2" "$s3" > "$dd/$nm.conf" 2>/dev/null || { bad "写入失败：$dd/$nm.conf"; return 1; }
    echo "  规格：$s1 | $s2 | $s3"
    echo "已启用 $nm：$dd/$nm.conf"
    if [ "${4:-}" = "--now" ]; then
      local epf
      if epf="$(init_pidfile)" && kill -0 "$(cat "$epf" 2>/dev/null)" 2>/dev/null; then
        kill -HUP "$(cat "$epf")" && echo "  已通知 init(pid $(cat "$epf")) 增量重载"
      else
        echo "  init 未运行；下次启动会自动包含该服务"
      fi
    else
      echo "  生效：motoko init reload（或加 --now 立即生效）"
    fi
    return 0 ;;
  disable)
    local nm="${2:-}"
    [ -n "$nm" ] || { bad "用法：motoko init disable <名>"; return 1; }
    rm -f "/etc/motoko/services.d/$nm.conf" 2>/dev/null
    if [ "${3:-}" = "--now" ]; then
      local dpf
      if dpf="$(init_pidfile)" && kill -0 "$(cat "$dpf" 2>/dev/null)" 2>/dev/null; then
        kill -HUP "$(cat "$dpf")" && echo "已停用 $nm 并通知 init 增量重载（运行中的会被停掉）"
        return 0
      fi
    fi
    echo "已停用 $nm（若在运行，motoko init reload 后消失）"
    return 0 ;;
  restart)
    # 用法：restart（全量，状态文件里所有在跑的） / restart <名|序号> [更多…]
    local pf2 k2 j2 m2
    local ridx=() rpids=() rcmds=()
    pf2="$(init_statefile)" || { warn "没有状态文件（init 还没跑过）"; return 1; }
    if [ "$#" -lt 2 ]; then
      while IFS=$'\t' read -r idx2 pid2 gen2 st2 b2; do
        [ -n "${idx2:-}" ] || continue
        [ "${pid2:-0}" -gt 0 ] 2>/dev/null || continue
        kill -0 "$pid2" 2>/dev/null || continue
        ridx+=("$idx2"); rpids+=("$pid2"); rcmds+=("${b2:-}")
      done < "$pf2"
      [ "${#ridx[@]}" -gt 0 ] || { warn "没有正在运行的服务"; return 0; }
    else
      j2=2
      while [ "$j2" -le "$#" ]; do
        k2="${!j2}"
        local fhit=-1 fidx="" fpid=0 fcmd=""
        while IFS=$'\t' read -r idx2 pid2 gen2 st2 b2; do
          [ -n "${idx2:-}" ] || continue
          local bb2="${b2%% *}"; bb2="${bb2##*/}"
          if [ "$idx2" = "$k2" ] || [ "$bb2" = "$k2" ]; then fhit=0; fidx="$idx2"; fpid="$pid2"; fcmd="${b2:-}"; fi
        done < "$pf2"
        if [ "$fhit" != "0" ]; then bad "没有服务 $k2（先 motoko init status 看序号/命令）"; j2=$((j2+1)); continue; fi
        if ! [ "${fpid:-0}" -gt 0 ] 2>/dev/null; then bad "$k2 当前没在跑（pid=$fpid）"; j2=$((j2+1)); continue; fi
        ridx+=("$fidx"); rpids+=("$fpid"); rcmds+=("$fcmd")
        j2=$((j2+1))
      done
      [ "${#ridx[@]}" -gt 0 ] || return 1
    fi
    for m2 in "${!ridx[@]}"; do kill -TERM "${rpids[$m2]}" 2>/dev/null; done
    echo "已对 ${#ridx[@]} 个服务发 SIGTERM（always/onfail 自动拉起，never 不会）："
    for m2 in "${!ridx[@]}"; do echo "  序号 ${ridx[$m2]}  pid=${rpids[$m2]}  ${rcmds[$m2]}"; done
    echo "等待 state 落新 pid…"
    local waited=0 allnew=0 npi=() ngen2=() nst3=()
    while [ "$waited" -lt 40 ]; do
      allnew=1
      npi=(); ngen2=(); nst3=()
      for m2 in "${!ridx[@]}"; do npi[$m2]="${rpids[$m2]}"; ngen2[$m2]="-"; nst3[$m2]="-"; done
      pf2="$(init_statefile)" || break
      while IFS=$'\t' read -r idx2 pid2 gen2 st2 b2; do
        [ -n "${idx2:-}" ] || continue
        for m2 in "${!ridx[@]}"; do
          if [ "${ridx[$m2]}" = "$idx2" ]; then npi[$m2]="$pid2"; ngen2[$m2]="$gen2"; nst3[$m2]="$st2"; fi
        done
      done < "$pf2"
      for m2 in "${!ridx[@]}"; do [ "${npi[$m2]}" != "${rpids[$m2]}" ] || allnew=0; done
      [ "$allnew" -eq 1 ] && break
      sleep 0.1; waited=$((waited+1))
    done
    for m2 in "${!ridx[@]}"; do
      if [ "${npi[$m2]}" != "${rpids[$m2]}" ]; then
        echo "  ✔ 序号 ${ridx[$m2]}  pid ${rpids[$m2]} → ${npi[$m2]}  gen=${ngen2[$m2]}  状态=${nst3[$m2]}"
      else
        echo "  · 序号 ${ridx[$m2]}  仍 pid=${npi[$m2]}（never 策略不自动拉起；索引变化时请 motoko init status 复核）"
      fi
    done
    return 0 ;;

  logs)
    local key="${2:-}" n="${3:-20}" ld2 st2 pid2 idx2 b2 hit2="-1" gen2
    [ -n "$key" ] || { bad "用法：motoko init logs <名|序号> [行数]"; return 1; }
    pf="$(init_statefile)" || { warn "没有状态文件（init 还没跑过）"; return 1; }
    while IFS=$'\t' read -r idx2 pid2 gen2 st2 b2; do
      [ -n "${idx2:-}" ] || continue
      local bb2="${b2%% *}"; bb2="${bb2##*/}"
      if [ "$idx2" = "$key" ] || [ "$bb2" = "$key" ]; then hit2="$idx2"; break; fi
    done < "$pf"
    [ "$hit2" != "-1" ] || { bad "没有服务 $key"; return 1; }
    ld2="$(init_logdir)" || { warn "找不到日志目录（/var/log/motoko 或 /tmp/motoko）"; return 1; }
    [ -r "$ld2/sv$hit2.log" ] || { bad "没有日志：$ld2/sv$hit2.log"; return 1; }
    tail -n "$n" "$ld2/sv$hit2.log"
    return 0 ;;
  deps) exec /usr/lib/motoko/bin/motoko-mo init deps ;;
  list)
    local dd=/etc/motoko/services.d
    if [ ! -d "$dd" ]; then echo "没有启用的服务（$dd 不存在）"; return 0; fi
    local n c=0
    for f in "$dd"/*.conf; do
      [ -f "$f" ] || continue
      n="${f##*/}"; n="${n%.conf}"
      printf '  %-18s %s\n' "$n" "$(head -1 "$f")"
      c=$((c+1))
    done
    [ "$c" -gt 0 ] || echo "  目录为空（$dd）"
    echo "  共 $c 个；主表之外的条目都从这里来，改完 motoko init reload"
    return 0 ;;
  start|"")
    pf="$(init_pidfile)" && { echo "init 已在运行 pid=$(cat "$pf")"; return 0; }
    [ -x "$bin" ] || { bad "moinit 缺失：$bin"; return 1; }
    shift 2>/dev/null || true
    svc="${1:-$svcd}"
    [ -r "$svc" ] || warn "服务表不存在：$svc（init 将空闲待命）"
    "$bin" --daemon "$svc" || { bad "init 启动失败"; return 1; }
    i=0
    while [ "$i" -lt 30 ]; do
      pf="$(init_pidfile)" && break
      sleep 0.1; i=$((i+1))
    done
    if pf="$(init_pidfile)"; then
      echo "init 已启动 pid=$(cat "$pf")  服务表=$svc"
      echo "  status / reload / stop 分别查看、热重载、优雅停止"
    else
      bad "init 未能写出 init.pid（详见 /var/run/motoko/init.log 或 /tmp/motoko/init.log）"
      return 1
    fi
    return 0 ;;
  *)
    bad "未知 init 子命令：$sub（可用: start run status reload stop restart enable disable list deps logs）"
    return 1 ;;
  esac
}

cmd_boot() {
  # 幂等开机：init 没在跑就拉起来（moinit 自带单实例守卫，重复调用安全）
  local pf ip svc
  svc="${1:-/etc/motoko/services.conf}"
  if pf="$(init_pidfile)"; then
    ip="$(cat "$pf" 2>/dev/null)"
    if [ -n "$ip" ] && kill -0 "$ip" 2>/dev/null; then
      echo "init 已在运行 pid=$ip"
      return 0
    fi
  fi
  [ -x /usr/lib/motoko/bin/moinit ] || { bad "moinit 缺失：/usr/lib/motoko/bin/moinit"; return 1; }
  [ -r "$svc" ] || warn "服务表不存在：$svc（init 将空闲待命）"
  /usr/lib/motoko/bin/moinit --daemon "$svc" || { bad "拉起 init 失败"; return 1; }
  local i2=0
  while [ "$i2" -lt 30 ]; do
    pf="$(init_pidfile)" && break
    sleep 0.1; i2=$((i2+1))
  done
  if pf="$(init_pidfile)"; then
    echo "init 已启动 pid=$(cat "$pf")  服务表=$svc"
    return 0
  fi
  bad "init 未能写出 init.pid"
  return 1
}

ensure_mo_exec
ensure_tmux_entry

case "${1:-help}" in
  info) cmd_info ;;
  version|--version|-v) cmd_version ;;
  pkg)
    shift
    case "${1:-}" in
      deb|apk) psub="$1"; shift; cmd_compat "$psub" "$@" ;;
      *)
        if [ -x /usr/lib/motoko/bin/motoko-pkg ]; then exec /usr/lib/motoko/bin/motoko-pkg "$@"; fi
        bad "motoko-pkg 缺失：原生包管理器只有墨语言这一份实现" ;;
    esac ;;
  build)
    shift
    if [ -x /usr/lib/motoko/bin/motoko-pkg ]; then exec /usr/lib/motoko/bin/motoko-pkg build "$@"; fi
    bad "motoko-pkg 缺失（.mpk 打包只有墨语言这一份实现）" ;;
  mo2x) shift; exec /usr/lib/motoko/bin/mo2x "$@" ;;
  mux) shift; exec /usr/lib/motoko/bin/mux "$@" ;;
  data)
    shift
    if [ -x /usr/lib/motoko/bin/motoko-mo ]; then exec /usr/lib/motoko/bin/motoko-mo data "$@"; fi
    bad "motoko-mo 缺失（/data 编排只有墨语言这一份实现）" ;;
  linux)
    shift
    if [ -x /usr/lib/motoko/bin/motoko-mo ]; then exec /usr/lib/motoko/bin/motoko-mo linux "$@"; fi
    bad "motoko-mo 缺失（linux 编排只有墨语言这一份实现）" ;;

  selinux)
    # selinux 兼容层已整体迁墨语言：只转发
    if [ -x /usr/lib/motoko/bin/motoko-mo ]; then
      exec /usr/lib/motoko/bin/motoko-mo selinux "$@"
    fi
    bad "motoko-mo 缺失"; return 1 ;;
  compat) shift; cmd_compat "$@" ;;
  kernel)
    shift
    if [ -x /usr/lib/motoko/bin/motoko-mo ]; then exec /usr/lib/motoko/bin/motoko-mo kernel "$@"; fi
    bad "motoko-mo 缺失（MoKernel 编排只有墨语言这一份实现）" ;;
  run)
    shift
    if [ -x /usr/lib/motoko/bin/motoko-mo ]; then exec /usr/lib/motoko/bin/motoko-mo kernel run "$@"; fi
    bad "motoko-mo 缺失" ;;
  init) shift; cmd_init "$@" ;;
  boot)
    shift
    if [ -x /usr/lib/motoko/bin/motoko-mo ]; then exec /usr/lib/motoko/bin/motoko-mo boot "$@"; fi
    cmd_boot "$@" ;;
  shell) shift; [ "${1:-}" = bash ] && exec /bin/bash -l || cmd_shell ;;
  doctor)
    if [ -x /usr/lib/motoko/bin/motoko-mo ]; then exec /usr/lib/motoko/bin/motoko-mo doctor; fi
    bad "motoko-mo 缺失，doctor 不可用（自检逻辑只有墨语言这一份）"; return 1 ;;
  service|svc)
    if [ -x /usr/lib/motoko/bin/motoko-mo ]; then exec /usr/lib/motoko/bin/motoko-mo service; fi
    warn "motoko-mo 缺失，无法列出服务（用 motoko init status）"; return 1 ;;
  help|--help|-h|"") cmd_help "${2:-}" ;;
  commands) cmd_help all ;;
  *) bad "未知命令：$1（motoko help）"; exit 1 ;;
esac
