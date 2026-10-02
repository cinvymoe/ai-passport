#!/usr/bin/env bash
# flash-remote.sh — copy a merged firmware image to a remote flashing host,
# verify it there, check the target device serial number, then flash it.
#
# Personal infrastructure stays out of the repository. Host, device serials,
# and tool paths come from an optional local env file (default:
# tools/flash-remote.local.env, gitignored) or from the environment:
#
#   FLASH_HOST="user@host"                 # required, e.g. user@192.0.2.10
#   FLASH_SN_1="AA:BB:CC:DD:EE:FF"         # serials for --device 1, --device 2, ...
#   FLASH_SN_2="11:22:33:44:55:66"
#   FLASH_ESTOOL="~/espflash-venv/bin/python -m esptool"   # remote esptool command
#   FLASH_TTY="/dev/ttyACM0"               # remote serial device
#   FLASH_BAUD="460800"                    # write-flash baud rate
#   FLASH_REMOTE_IMAGE="~/FoloToy-AI-Passport-full.bin"    # remote image path
#
# Usage:
#   tools/flash-remote.sh --device 1
#   tools/flash-remote.sh --device 2 --image build/FoloToy-AI-Passport-full.bin
#   tools/flash-remote.sh --sn AA:BB:CC:DD:EE:FF
#   tools/flash-remote.sh --allow-any-device            # no serial check (opt-in)
#   tools/flash-remote.sh --check                       # copy + verify + serial check only
#   tools/flash-remote.sh --dry-run                     # print the plan, execute nothing
#
# The script always fails closed: without an expected serial (from --sn,
# --device, or FLASH_SN) it refuses to flash unless --allow-any-device is given.
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"

usage() {
    sed -n '2,30p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

die() {
    printf 'error: %s\n' "$*" >&2
    exit 1
}

log() {
    printf '%s\n' "$*"
}

image="${FLASH_IMAGE:-$repo_root/build/FoloToy-AI-Passport-full.bin}"
env_file="$repo_root/tools/flash-remote.local.env"

# Pre-scan for --env so the CLI can point at a different file before loading.
prev=""
for arg in "$@"; do
    case "$prev" in
        --env) env_file="$arg" ;;
    esac
    prev="$arg"
    case "$arg" in
        --env=*) env_file="${arg#--env=}" ;;
    esac
done

if [[ -f "$env_file" ]]; then
    # shellcheck disable=SC1090
    source "$env_file"
fi

host="${FLASH_HOST:-}"
tty="${FLASH_TTY:-/dev/ttyACM0}"
baud="${FLASH_BAUD:-460800}"
estool="${FLASH_ESTOOL:-~/espflash-venv/bin/python -m esptool}"
remote_image="${FLASH_REMOTE_IMAGE:-~/FoloToy-AI-Passport-full.bin}"
device=""
sn="${FLASH_SN:-}"
check_only=0
dry_run=0
allow_any=0

while (($#)); do
    case "$1" in
        --image) image="$2"; shift 2 ;;
        --host) host="$2"; shift 2 ;;
        --device) device="$2"; shift 2 ;;
        --sn) sn="$2"; shift 2 ;;
        --tty) tty="$2"; shift 2 ;;
        --baud) baud="$2"; shift 2 ;;
        --remote-image) remote_image="$2"; shift 2 ;;
        --env) shift 2 ;;
        --check) check_only=1; shift ;;
        --dry-run) dry_run=1; shift ;;
        --allow-any-device) allow_any=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) usage >&2; die "unknown option: $1" ;;
    esac
done

if [[ -n "$device" && -z "$sn" ]]; then
    case "$device" in
        [1-9]) ;;
        *) die "--device expects a number (1-9), got: $device" ;;
    esac
    var="FLASH_SN_$device"
    sn="${!var:-}"
    [[ -n "$sn" ]] || die "FLASH_SN_$device is not set; define it in $env_file or pass --sn"
fi

[[ -n "$host" ]] || die "no flashing host; set FLASH_HOST in $env_file or pass --host"
[[ -f "$image" ]] || die "image not found: $image (build it with ./tools/validate.sh --firmware)"
[[ "$tty" =~ ^/dev/[A-Za-z0-9._/-]+$ ]] || die "invalid --tty: $tty"
[[ -n "$sn" || "$allow_any" == 1 ]] || die "refusing to flash without an expected serial; pass --device N, --sn, or --allow-any-device"
[[ "$sn" != *[[:space:]]* ]] || die "invalid serial: $sn"
[[ "$remote_image" =~ ^[A-Za-z0-9._/~+-]+$ ]] || die "invalid --remote-image: $remote_image"

image_bytes="$(wc -c < "$image" | tr -d ' ')"
if command -v md5sum >/dev/null 2>&1; then
    local_md5="$(md5sum "$image" | awk '{print $1}')"
else
    local_md5="$(md5 -q "$image")"
fi

# Remote commands run through the remote shell; expand a leading ~ to $HOME
# there (tilde inside quotes is literal). The path regex above forbids shell
# metacharacters, so unquoted use in the remote command is safe.
remote_path="$remote_image"
if [[ "$remote_path" == "~"* ]]; then
    remote_path="\$HOME${remote_path#\~}"
fi

log "image:  $image ($image_bytes bytes, md5 $local_md5)"
log "host:   $host"
log "device: ${sn:-<any device>} on $tty @ ${baud} baud"

if ((dry_run)); then
    log "plan:"
    log "  1. scp $image $host:$remote_image"
    log "  2. ssh $host md5sum $remote_image   (verify against local md5)"
    log "  3. ssh $host udevadm info -q property -n $tty | ID_USB_SERIAL_SHORT   (verify serial)"
    if ((check_only)); then
        log "  4. (--check) stop before flashing"
    else
        log "  4. ssh $host $estool --chip esp32c3 -p $tty -b $baud --before default_reset --after hard_reset write-flash 0x0 $remote_image"
    fi
    log "dry-run: nothing executed"
    exit 0
fi

log "[1/4] copying image ..."
scp "$image" "$host:$remote_image"

log "[2/4] verifying remote copy ..."
remote_md5="$(ssh "$host" "md5sum -- $remote_path 2>/dev/null" | awk 'NR==1{print $1}')"
[[ -n "$remote_md5" ]] || die "remote image missing or unreadable: $remote_image"
[[ "$remote_md5" == "$local_md5" ]] || die "remote md5 mismatch: $remote_md5 != $local_md5"
log "md5 ok: $remote_md5"

log "[3/4] checking device serial ..."
found_sn="$(ssh "$host" "udevadm info -q property -n '$tty' 2>/dev/null | sed -n 's/^ID_USB_SERIAL_SHORT=//p' | head -n1")"
if [[ -z "$found_sn" ]]; then
    # Fallback: parse the USB serial out of the stable by-id symlink name.
    found_sn="$(ssh "$host" "ls /dev/serial/by-id/ 2>/dev/null | sed -n 's/.*_\([0-9A-Fa-f:]\{17\}\)-if[0-9]*\$/\1/p' | head -n1")"
fi
if [[ -n "$sn" ]]; then
    [[ "$found_sn" == "$sn" ]] || die "serial mismatch: expected $sn, found ${found_sn:-<none>}; not flashing"
    log "serial ok: $found_sn"
elif [[ -n "$found_sn" ]]; then
    log "warning: --allow-any-device set; flashing $found_sn without an expected serial"
else
    log "warning: --allow-any-device set and no serial could be read; flashing anyway"
fi

if ((check_only)); then
    log "[4/4] --check: copy, checksum, and serial check passed; skipping flash"
    exit 0
fi

log "[4/4] flashing ..."
ssh "$host" "$estool --chip esp32c3 -p '$tty' -b '$baud' --before default_reset --after hard_reset write-flash 0x0 $remote_path"
log "flash: PASS (device ${found_sn:-unknown})"
