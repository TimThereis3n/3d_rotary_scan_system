#!/usr/bin/env bash
# Copy target headers/runtime development files; never change the Jetson.
set -euo pipefail
script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
work_root="${THREEDRR_WORK_ROOT:-$HOME/3drr-arm64}"
target="${1:-jetson}"
sysroot="$work_root/sysroot"
mkdir -p "$sysroot" "$work_root/logs"
ssh -o BatchMode=yes -o ConnectTimeout=10 "$target" 'test "$(uname -m)" = aarch64'
export RSYNC_RSH='ssh -o BatchMode=yes -o ConnectTimeout=10'
rsync -azR --stats "$target:/usr/include" "$sysroot/"

# -a with --files-from deliberately omits recursive directory traversal.
# Include start objects, linker scripts, SONAME links and their real files.
ssh -o BatchMode=yes "$target" bash -s > "$work_root/logs/base-sysroot-files.txt" <<'REMOTE'
set -euo pipefail
{
    dpkg-query -L libc6 libc6-dev libusb-1.0-0 libusb-1.0-0-dev libudev1 libgcc-s1 libstdc++6
    ldd /usr/lib/aarch64-linux-gnu/libusb-1.0.so.0 | awk '/=> \/|^[[:space:]]*\// { for (i=1;i<=NF;i++) if ($i ~ /^\//) print $i }'
} | sort -u | while IFS= read -r path; do
    case "$path" in
        /lib/*|/lib64/*|/usr/lib/*)
            if test -f "$path" || test -L "$path"; then
                printf '%s\n' "$path"
                readlink -f "$path"
            fi
            ;;
    esac
done | sort -u
REMOTE
rsync -az --stats --files-from="$work_root/logs/base-sysroot-files.txt" \
    "$target:/" "$sysroot/"
python3 "$script_dir/relocate-sysroot.py" "$sysroot"
printf 'Base sysroot ready: %s\n' "$sysroot"
