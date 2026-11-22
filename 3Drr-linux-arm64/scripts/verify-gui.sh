#!/usr/bin/env bash
set -euo pipefail

target="${THREEDRR_JETSON_TARGET:-jetson}"
target_home="$(ssh -o BatchMode=yes "$target" 'printf %s "$HOME"')"
target_dir="$target_home/3drr-arm64-validation/gui"

ssh -o BatchMode=yes "$target" bash -s -- "$target_dir" <<'REMOTE'
set -euo pipefail
app_dir="$1"
export LD_LIBRARY_PATH="$app_dir/lib:/opt/pylon/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$app_dir/plugins"
export QT_QPA_PLATFORM_PLUGIN_PATH="$app_dir/plugins/platforms"
export QT_QPA_PLATFORM=offscreen

test "$(uname -m)" = aarch64
test -f "$app_dir/lib/libQt6Network.so.6"
test -f "$app_dir/mobile_service/scan_service.py"
test -f "$app_dir/mobile_service/knowledge_base.py"
test -f "$app_dir/mobile_service/qr_vendor/qrcode/__init__.py"
for binary in reconstruction_gui mobile_connection_test host_progress_test point_cloud_formats_test cloud_cleanup_test manual_alignment_test point_cloud_preview_test mesh_processing_test task_paths_test \
    camera_parameters_test hardware_protocol_test hardware_controls_test \
    dlp_read_timing_test \
    applications/reconstruction_cpp/build/ICP_reconstruction \
    applications/static_scan/build/static_scan \
    applications/PST16_CyclicGC/cpp/build/capture_once \
    applications/rotary_scan/build/rotary_scan \
    applications/rotary_scan/build/online_scan; do
    path="$app_dir/$binary"
    test -x "$path"
    printf '\n[ldd] %s\n' "$binary"
    dependencies="$(ldd "$path")"
    printf '%s\n' "$dependencies"
    if printf '%s\n' "$dependencies" | grep -q 'not found'; then
        printf 'Unresolved runtime dependency for %s\n' "$binary" >&2
        exit 1
    fi
done

# These directories are also the GUI's project-root discovery markers.
test -d "$app_dir/applications/reconstruction_gui"

for plugin in "$app_dir/plugins/platforms/libqxcb.so" \
    "$app_dir/plugins/platforms/libqoffscreen.so"; do
    printf '\n[ldd] %s\n' "${plugin##*/}"
    dependencies="$(ldd "$plugin")"
    printf '%s\n' "$dependencies"
    if printf '%s\n' "$dependencies" | grep -q 'not found'; then
        printf 'Unresolved Qt platform plugin dependency: %s\n' "$plugin" >&2
        exit 1
    fi
done

cd "$app_dir"
for test_binary in mobile_connection_test host_progress_test point_cloud_formats_test cloud_cleanup_test manual_alignment_test point_cloud_preview_test mesh_processing_test task_paths_test \
    camera_parameters_test hardware_protocol_test hardware_controls_test \
    dlp_read_timing_test; do
    printf '\n[run] %s\n' "$test_binary"
    "./$test_binary"
done
REMOTE
