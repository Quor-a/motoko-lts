#!/bin/bash
# Motoko Security Policy（MSP）用户空间 SELinux 兼容层。
# 不读写 Android 的 SELinux；策略、上下文、审计全部在 Motoko 的 /data 内。

MSP_SECURITY_ROOT="${MOTOKO_SECURITY_ROOT:-/data/motoko/security}"
MSP_SELINUXFS="${MOTOKO_SELINUXFS:-/sys/fs/selinux}"
MSP_CONFIG="${MOTOKO_SELINUX_CONFIG:-/etc/selinux/config}"
MSP_CONTEXTS="${MOTOKO_SELINUX_CONTEXTS:-/etc/selinux/motoko/contexts/files/file_contexts}"
MSP_RULES="${MOTOKO_SELINUX_RULES:-/etc/selinux/motoko/policy/rules.tsv}"
MSP_LABELS="${MOTOKO_SECURITY_LABELS:-$MSP_SECURITY_ROOT/labels.tsv}"
MSP_AUDIT="${MOTOKO_SECURITY_AUDIT:-$MSP_SECURITY_ROOT/audit.log}"
MSP_MODE_FILE="${MOTOKO_SECURITY_MODE:-$MSP_SECURITY_ROOT/mode}"

msp_init_dirs() {
  mkdir -p "$MSP_SECURITY_ROOT" "$MSP_SECURITY_ROOT/selinuxfs" 2>/dev/null || true
  mkdir -p "$(dirname "$MSP_LABELS")" 2>/dev/null || true
  [ -f "$MSP_LABELS" ] || : > "$MSP_LABELS" 2>/dev/null || true
  [ -f "$MSP_AUDIT" ] || : > "$MSP_AUDIT" 2>/dev/null || true
  if [ ! -f "$MSP_SECURITY_ROOT/selinuxfs/enforce" ]; then
    printf '0\n' > "$MSP_SECURITY_ROOT/selinuxfs/enforce" 2>/dev/null || true
  fi
  if [ ! -f "$MSP_MODE_FILE" ]; then
    printf '0\n' > "$MSP_MODE_FILE" 2>/dev/null || true
  fi
}

msp_config_value() {
  local key="$1" line
  [ -r "$MSP_CONFIG" ] || return 1
  while IFS= read -r line; do
    case "$line" in
      "$key="*) printf '%s\n' "${line#*=}" | tr -d '[:space:]'; return 0 ;;
    esac
  done < "$MSP_CONFIG"
  return 1
}

msp_enabled() {
  local v
  v=$(msp_config_value SELINUX) || v=permissive
  [ "$v" != "disabled" ]
}

msp_is_enforcing() {
  local n
  n=$(cat "$MSP_SECURITY_ROOT/selinuxfs/enforce" 2>/dev/null || cat "$MSP_MODE_FILE" 2>/dev/null || echo 0)
  [ "$n" = "1" ]
}

msp_mode() {
  if msp_is_enforcing; then echo "Enforcing"; else echo "Permissive"; fi
}

msp_set_mode() {
  local m="$1" n
  case "$m" in
    1|enforcing|Enforcing|ENFORCING) n=1; m=Enforcing ;;
    0|permissive|Permissive|PERMISSIVE) n=0; m=Permissive ;;
    *) echo "setenforce: 只接受 0/1/Enforcing/Permissive" >&2; return 2 ;;
  esac
  msp_init_dirs
  printf '%s\n' "$n" > "$MSP_SECURITY_ROOT/selinuxfs/enforce" 2>/dev/null || true
  printf '%s\n' "$n" > "$MSP_MODE_FILE" 2>/dev/null || true
  printf '%s\n' "$(printf '%s' "$m" | tr 'A-Z' 'a-z')" > "$MSP_SECURITY_ROOT/selinuxfs/status" 2>/dev/null || true
  # Keep the fake /sys/fs/selinux mirror in sync when the bind is active.
  [ -w "$MSP_SELINUXFS/enforce" ] && printf '%s\n' "$n" > "$MSP_SELINUXFS/enforce" 2>/dev/null || true
  printf '%s\n' "$m"
}

msp_canon() {
  local p="$1"
  if [ -e "$p" ]; then readlink -f "$p" 2>/dev/null || printf '%s\n' "$p"; else
    case "$p" in /*) printf '%s\n' "$p" ;; *) printf '%s/%s\n' "$PWD" "$p" ;; esac
  fi
}

msp_default_context() {
  local p="$1" pat ctx
  [ -r "$MSP_CONTEXTS" ] || { echo "u:object_r:motoko_file:s0"; return; }
  while IFS=$'\t' read -r pat ctx; do
    pat="${pat%$'\r'}"; ctx="${ctx%$'\r'}"
    [ -n "$pat" ] || continue
    case "$pat" in \#*) continue ;; esac
    if [[ "$p" =~ $pat ]]; then printf '%s\n' "$ctx"; return 0; fi
  done < "$MSP_CONTEXTS"
  echo "u:object_r:motoko_file:s0"
}

msp_context() {
  local p ctx
  p=$(msp_canon "$1")
  if [ -r "$MSP_LABELS" ]; then
    ctx=$(awk -F'\t' -v p="$p" '$1==p {print $2; exit}' "$MSP_LABELS")
    [ -n "$ctx" ] && { printf '%s\n' "$ctx"; return 0; }
  fi
  msp_default_context "$p"
}

msp_set_label() {
  local p ctx tmp
  p=$(msp_canon "$1")
  ctx="${2:-}"
  [ -n "$ctx" ] || ctx=$(msp_default_context "$p")
  case "$ctx" in
    u:object_r:*:s[0-9]*|u:object_r:*:s[0-9]*:*) ;;
    *) echo "chcon: 无效上下文：$ctx" >&2; return 1 ;;
  esac
  msp_init_dirs
  tmp=$(mktemp "${TMPDIR:-/tmp}/msp-labels.XXXXXX") || return 1
  awk -F'\t' -v p="$p" '$1!=p' "$MSP_LABELS" > "$tmp" 2>/dev/null || true
  printf '%s\t%s\n' "$p" "$ctx" >> "$tmp"
  mv -f "$tmp" "$MSP_LABELS"
}

msp_clear_label() {
  local p tmp
  p=$(msp_canon "$1")
  msp_init_dirs
  tmp=$(mktemp "${TMPDIR:-/tmp}/msp-labels.XXXXXX") || return 1
  awk -F'\t' -v p="$p" '$1!=p' "$MSP_LABELS" > "$tmp" 2>/dev/null || true
  mv -f "$tmp" "$MSP_LABELS"
}

msp_type_of() {
  local ctx="$1" t
  t="${ctx#*:object_r:}"; t="${t%%:*}"
  [ "$t" != "$ctx" ] && printf '%s\n' "$t" || printf '%s\n' "motoko_file"
}

msp_domain_type() {
  case "$1" in
    *:r:*) local d="${1#*:r:}"; printf '%s\n' "${d%%:*}" ;;
    *) printf '%s\n' "$1" ;;
  esac
}

msp_log() {
  msp_init_dirs
  printf '%s\t%s\t%s\t%s\t%s\n' "$(date '+%F %T')" "$1" "$2" "$3" "$4" >> "$MSP_AUDIT" 2>/dev/null || true
}

msp_check() {
  local path="$1" perm="$2" domain="${3:-${MOTOKO_DOMAIN:-motoko}}"
  local p ctx type d t perms allowed=0
  p=$(msp_canon "$path"); ctx=$(msp_context "$p"); type=$(msp_type_of "$ctx")
  domain=$(msp_domain_type "$domain")
  if [ -r "$MSP_RULES" ]; then
    while IFS=$'\t' read -r d t perms; do
      d="${d%$'\r'}"; t="${t%$'\r'}"; perms="${perms%$'\r'}"
      [ -n "$d" ] || continue
      case "$d" in \#*) continue ;; esac
      [ "$d" = "$domain" ] || [ "$d" = "*" ] || continue
      [ "$t" = "$type" ] || [ "$t" = "*" ] || continue
      if [ "$perms" = "*" ]; then allowed=1; break; fi
      case ",$perms," in *,"$perm",*) allowed=1; break ;; esac
    done < "$MSP_RULES"
  fi
  if [ "$allowed" = "1" ]; then
    msp_log "$domain" "$p" "$perm" "allow"
    return 0
  fi
  if msp_is_enforcing; then
    msp_log "$domain" "$p" "$perm" "denied"
    return 1
  else
    msp_log "$domain" "$p" "$perm" "would_deny"
    return 0
  fi
}
