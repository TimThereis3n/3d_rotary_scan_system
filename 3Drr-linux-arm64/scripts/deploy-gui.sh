#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
arm64_root="$(cd -- "$script_dir/.." && pwd)"
work_root="${THREEDRR_WORK_ROOT:-$HOME/3drr-arm64}"
build_dir="$work_root/build/reconstruction_gui"
qt_root="$work_root/stage/qt65-arm64"
cypress_lib="$work_root/stage/cypress/lib"
target="${THREEDRR_JETSON_TARGET:-jetson}"

test -x "$build_dir/reconstruction_gui"
test -f "$qt_root/lib/libQt6Core.so.6"
test -f "$qt_root/plugins/platforms/libqxcb.so"
test -f "$qt_root/plugins/platforms/libqoffscreen.so"
test -f "$cypress_lib/libcyusbserial.so.1.0.0"

target_home="$(ssh -o BatchMode=yes "$target" 'printf %s "$HOME"')"
target_dir="$target_home/3drr-arm64-validation/gui"
ssh -o BatchMode=yes "$target" "mkdir -p '$target_dir/lib' '$target_dir/plugins/platforms' '$target_dir/plugins/xcbglintegrations'"

rsync -a -- "$build_dir/reconstruction_gui" \
    "$build_dir/point_cloud_preview_test" \
    "$build_dir/task_paths_test" \
    "$build_dir/camera_parameters_test" \
    "$build_dir/hardware_protocol_test" \
    "$build_dir/hardware_controls_test" \
    "$build_dir/dlp_read_timing_test" \
    "$target:$target_dir/"
rsync -a -- "$qt_root"/lib/libQt6*.so* "$target:$target_dir/lib/"
rsync -a -- "$cypress_lib"/libcyusbserial.so* "$target:$target_dir/lib/"
rsync -a -- "$qt_root/plugins/platforms/libqxcb.so" \
    "$qt_root/plugins/platforms/libqoffscreen.so" \
    "$target:$target_dir/plugins/platforms/"
if compgen -G "$qt_root/plugins/xcbglintegrations/*.so" > /dev/null; then
    rsync -a -- "$qt_root"/plugins/xcbglintegrations/*.so \
        "$target:$target_dir/plugins/xcbglintegrations/"
fi
rsync -a -- "$arm64_root/deploy/gui/qt.conf" \
    "$arm64_root/deploy/gui/run-gui.sh" "$target:$target_dir/"
ssh -o BatchMode=yes "$target" \
    "chmod +x '$target_dir/run-gui.sh' '$target_dir/reconstruction_gui'"

printf 'Deployed ARM64 GUI bundle to %s:%s\n' "$target" "$target_dir"
