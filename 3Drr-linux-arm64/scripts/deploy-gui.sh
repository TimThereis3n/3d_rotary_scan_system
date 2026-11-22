#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
arm64_root="$(cd -- "$script_dir/.." && pwd)"
repo_root="$(cd -- "$arm64_root/.." && pwd)"
work_root="${THREEDRR_WORK_ROOT:-$HOME/3drr-arm64}"
build_dir="$work_root/build/reconstruction_gui"
qt_root="$work_root/stage/qt65-arm64"
cypress_lib="$work_root/stage/cypress/lib"
target="${THREEDRR_JETSON_TARGET:-jetson}"
gui_only=false
if [[ "${1:-}" == --gui-only && $# == 1 ]]; then
    gui_only=true
elif (( $# != 0 )); then
    printf 'Usage: %s [--gui-only]\n' "$0" >&2
    exit 2
fi

test -x "$build_dir/reconstruction_gui"
test -f "$qt_root/lib/libQt6Network.so.6"
test -f "$build_dir/mobile_service/scan_service.py"
test -f "$build_dir/mobile_service/geometry.py"
test -f "$build_dir/mobile_service/ai_assistant.py"
test -f "$build_dir/mobile_service/knowledge_base.py"
test -f "$build_dir/mobile_service/qr_vendor/qrcode/__init__.py"
if ! "$gui_only"; then
    test -f "$qt_root/lib/libQt6Core.so.6"
    test -f "$qt_root/plugins/platforms/libqxcb.so"
    test -f "$qt_root/plugins/platforms/libqoffscreen.so"
    test -f "$cypress_lib/libcyusbserial.so.1.0.0"
fi
test -f "$repo_root/applications/reconstruction_gui/GUI.png"

# The GUI and online launcher resolve backends relative to applications/.
# Validate every executable before making any changes on the target.
gui_binaries=(
    reconstruction_gui mobile_connection_test host_progress_test point_cloud_formats_test cloud_cleanup_test manual_alignment_test point_cloud_preview_test mesh_processing_test task_paths_test
    camera_parameters_test hardware_protocol_test hardware_controls_test
    dlp_read_timing_test
)
for binary in "${gui_binaries[@]}"; do
    test -x "$build_dir/$binary"
    aarch64-linux-gnu-readelf -h "$build_dir/$binary" | grep -q 'Machine:.*AArch64'
done
backend_paths=(
    "static_scan/static_scan"
    "rotary_scan/rotary_scan"
    "rotary_scan/online_scan"
    "reconstruction/ICP_reconstruction"
    "t16_capture/capture_once"
)
if ! "$gui_only"; then
    for relative in "${backend_paths[@]}"; do
        test -x "$work_root/build/$relative"
        aarch64-linux-gnu-readelf -h "$work_root/build/$relative" | grep -q 'Machine:.*AArch64'
    done
fi

target_home="$(ssh -o BatchMode=yes "$target" 'printf %s "$HOME"')"
target_dir="$target_home/3drr-arm64-validation/gui"
if "$gui_only"; then
    # An existing bundle supplies the tested private runtime and native CUDA backend.
    ssh -o BatchMode=yes "$target" "test -x '$target_dir/run-gui.sh' && test -f '$target_dir/qt.conf' && test -f '$target_dir/lib/libQt6Core.so.6'"
fi
ssh -o BatchMode=yes "$target" "mkdir -p '$target_dir/lib' '$target_dir/plugins/platforms' '$target_dir/plugins/xcbglintegrations'"

rsync -a -- "$build_dir/reconstruction_gui" \
    "$build_dir/mobile_connection_test" \
    "$build_dir/host_progress_test" \
    "$build_dir/point_cloud_formats_test" \
    "$build_dir/cloud_cleanup_test" \
    "$build_dir/manual_alignment_test" \
    "$build_dir/point_cloud_preview_test" \
    "$build_dir/mesh_processing_test" \
    "$build_dir/task_paths_test" \
    "$build_dir/camera_parameters_test" \
    "$build_dir/hardware_protocol_test" \
    "$build_dir/hardware_controls_test" \
    "$build_dir/dlp_read_timing_test" \
    "$target:$target_dir/"
rsync -a -- "$qt_root"/lib/libQt6Network.so* "$target:$target_dir/lib/"
rsync -a -- "$build_dir/mobile_service" "$target:$target_dir/"

ssh -o BatchMode=yes "$target" bash -s -- "$target_dir" <<'REMOTE'
set -euo pipefail
app_dir="$1"
mkdir -p "$app_dir/applications/reconstruction_gui" \
    "$app_dir/applications/reconstruction_cpp/build" \
    "$app_dir/applications/static_scan/build" \
    "$app_dir/applications/rotary_scan/build"
mkdir -p "$app_dir/applications/PST16_CyclicGC/cpp/build"
REMOTE
if ! "$gui_only"; then
    rsync -a -- "$work_root/build/reconstruction/ICP_reconstruction" \
        "$target:$target_dir/applications/reconstruction_cpp/build/"
    rsync -a -- "$work_root/build/static_scan/static_scan" \
        "$target:$target_dir/applications/static_scan/build/"
    rsync -a -- "$work_root/build/t16_capture/capture_once" \
        "$target:$target_dir/applications/PST16_CyclicGC/cpp/build/"
    rsync -a -- "$work_root/build/rotary_scan/rotary_scan" \
        "$work_root/build/rotary_scan/online_scan" \
        "$target:$target_dir/applications/rotary_scan/build/"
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
        "$arm64_root/deploy/gui/run-gui.sh" \
        "$arm64_root/deploy/gui/install-gui-desktop.sh" \
        "$arm64_root/deploy/gui/org.3drr.Scanner.desktop.in" "$target:$target_dir/"
fi
rsync -a -- "$repo_root/applications/reconstruction_gui/GUI.png" "$target:$target_dir/"
ssh -o BatchMode=yes "$target" \
    "chmod +x '$target_dir/run-gui.sh' '$target_dir/reconstruction_gui'"
ssh -o BatchMode=yes "$target" bash "$target_dir/install-gui-desktop.sh"

printf 'Deployed ARM64 GUI bundle to %s:%s\n' "$target" "$target_dir"
