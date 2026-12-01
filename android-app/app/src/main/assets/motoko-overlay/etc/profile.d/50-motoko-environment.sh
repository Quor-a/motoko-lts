# Motoko LTS login environment.
#
# TZ is not hard-coded here. Android stores the device timezone in
# persist.sys.timezone; the app also materialises /etc/timezone and
# /etc/localtime before the first shell starts. This file is the fallback for
# shells launched from inside the rootfs (for example a child `bash -l`).
#
# C.UTF-8 is built into the bundled glibc, so no locale-archive is required
# just to get a working UTF-8 locale. Keep LC_ALL explicit for tmux, Python and
# other C programs that call setlocale(LC_ALL, "").
if [ -z "${TZ:-}" ]; then
    _motoko_tz="$(/system/bin/getprop persist.sys.timezone 2>/dev/null)"
    case "$_motoko_tz" in
        ""|/*|*..*)
            # Empty, absolute or traversal-shaped values are never trusted.
            _motoko_tz=""
            ;;
    esac
    if [ -n "$_motoko_tz" ] && [ -f "/usr/share/zoneinfo/$_motoko_tz" ]; then
        export TZ="$_motoko_tz"
    elif [ -f /etc/timezone ]; then
        _motoko_tz="$(sed -n '1p' /etc/timezone 2>/dev/null)"
        [ -n "$_motoko_tz" ] && [ -f "/usr/share/zoneinfo/$_motoko_tz" ] && export TZ="$_motoko_tz"
    fi
    unset _motoko_tz
fi

export LANG="${LANG:-C.UTF-8}"
export LC_ALL="${LC_ALL:-C.UTF-8}"
