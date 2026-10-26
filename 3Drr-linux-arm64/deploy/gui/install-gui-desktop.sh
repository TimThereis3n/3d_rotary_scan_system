#!/usr/bin/env bash
# Install only this application's icon and launchers for the current user.
set -euo pipefail
app_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
data_home="${XDG_DATA_HOME:-$HOME/.local/share}"
desktop_id=org.3drr.Scanner
launcher="$app_dir/$desktop_id.desktop"
test -f "$app_dir/GUI.png"
test -x "$app_dir/run-gui.sh"
python3 - "$app_dir" "$launcher" <<'PY'
from pathlib import Path
import sys
app_dir, output = sys.argv[1:]
template = (Path(app_dir) / "org.3drr.Scanner.desktop.in").read_text(encoding="utf-8")
lines = []
for line in template.splitlines():
    directory = app_dir.replace("\\", "\\\\")
    if line.startswith("Exec="):
        directory = app_dir.replace("%", "%%")
        for character in ("\\", '"', "`", "$"):
            directory = directory.replace(character, "\\" + character)
        # Desktop string escaping is processed before Exec command quoting.
        directory = directory.replace("\\", "\\\\")
    lines.append(line.replace("@APP_DIR@", directory))
Path(output).write_text("\n".join(lines) + "\n", encoding="utf-8")
PY
if command -v desktop-file-validate > /dev/null; then
    desktop-file-validate "$launcher"
fi
install -Dm 0644 -- "$app_dir/GUI.png" "$data_home/icons/hicolor/512x512/apps/$desktop_id.png"
install -Dm 0644 -- "$launcher" "$data_home/applications/$desktop_id.desktop"

desktop_dir=""
if command -v xdg-user-dir > /dev/null; then
    desktop_dir="$(xdg-user-dir DESKTOP)"
elif test -d "$HOME/Desktop"; then
    desktop_dir="$HOME/Desktop"
fi
if test -n "$desktop_dir" && test "$desktop_dir" != "$HOME"; then
    install -Dm 0755 -- "$launcher" "$desktop_dir/$desktop_id.desktop"
    if command -v gio > /dev/null; then
        if test -S "/run/user/$(id -u)/bus"; then
            export DBUS_SESSION_BUS_ADDRESS="unix:path=/run/user/$(id -u)/bus"
        fi
        gio set "$desktop_dir/$desktop_id.desktop" metadata::trusted true 2>/dev/null || true
    fi
fi
if command -v gtk-update-icon-cache > /dev/null; then
    gtk-update-icon-cache -f -t "$data_home/icons/hicolor" > /dev/null 2>&1 || true
fi
if command -v update-desktop-database > /dev/null; then
    update-desktop-database "$data_home/applications"
fi
printf 'Installed scanner application icon and launchers for the current user.\n'
