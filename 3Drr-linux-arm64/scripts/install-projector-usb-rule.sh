#!/usr/bin/env bash
# Run on Jetson in a terminal; sudo asks locally when authentication is needed.
set -euo pipefail
script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
rule_name=70-3drr-projector-usb.rules
rule_source="$script_dir/../deploy/udev/$rule_name"
# Deployment to the validation bundle keeps the installer next to its rule.
if test ! -f "$rule_source"; then rule_source="$script_dir/$rule_name"; fi
test -f "$rule_source"
getent group plugdev > /dev/null
rule_target="/etc/udev/rules.d/$rule_name"
if test -e "$rule_target" && ! cmp -s "$rule_source" "$rule_target"; then
    printf 'Existing rule differs; inspect it before replacing: %s\n' "$rule_target" >&2
    exit 1
fi
sudo install -m 0644 -- "$rule_source" "$rule_target"
sudo udevadm control --reload-rules
for device in /sys/bus/usb/devices/*; do
    test -f "$device/idVendor" && test -f "$device/idProduct" || continue
    if test "$(cat "$device/idVendor")" = 04b4 && test "$(cat "$device/idProduct")" = 000a; then
        sudo udevadm trigger --action=change "$device"
    fi
done
sudo udevadm settle
printf 'Installed projector USB access rule. Restart the scanner GUI and reconnect the projector.\n'
