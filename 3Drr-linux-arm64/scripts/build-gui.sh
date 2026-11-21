#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
arm64_root="$(cd -- "$script_dir/.." && pwd)"
repo_root="$(cd -- "$arm64_root/.." && pwd)"
work_root="${THREEDRR_WORK_ROOT:-$HOME/3drr-arm64}"
sysroot="${THREEDRR_SYSROOT:-$work_root/sysroot}"
qt_root="$work_root/stage/qt65-arm64"
build_dir="$work_root/build/reconstruction_gui"
cypress_library="$work_root/stage/cypress/lib/libcyusbserial.so.1.0.0"

test -f "$qt_root/lib/cmake/Qt6/Qt6Config.cmake"
test -f "$sysroot/opt/pylon/share/pylon/cmake/pylon-config.cmake"
test -f "$cypress_library"
export THREEDRR_SYSROOT="$sysroot"
export THREEDRR_EXTRA_FIND_ROOTS="$qt_root;$sysroot/opt/pylon"
qt_host_options=()
if test -n "${THREEDRR_QT_HOST_ROOT:-}"; then
    test -f "$THREEDRR_QT_HOST_ROOT/lib/cmake/Qt6/Qt6Config.cmake" || {
        printf 'Qt host installation is missing: %s\n' "$THREEDRR_QT_HOST_ROOT" >&2
        exit 1
    }
    qt_host_options+=("-DQT_HOST_PATH=$THREEDRR_QT_HOST_ROOT")
fi

cmake -S "$repo_root/applications/reconstruction_gui" -B "$build_dir" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$arm64_root/cmake/toolchains/jetson-aarch64.cmake" \
    -DCMAKE_SYSROOT="$sysroot" -DCMAKE_BUILD_TYPE=Release \
    "-DCMAKE_PREFIX_PATH=$qt_root" \
    "-DQt6_DIR=$qt_root/lib/cmake/Qt6" \
    "-DPCL_DIR=$sysroot/usr/lib/aarch64-linux-gnu/cmake/pcl" \
    "-DOpenCV_DIR=$sysroot/usr/lib/cmake/opencv4" \
    "-DGUI_PCL_ROOT=$sysroot/usr" \
    "-DCYUSB_SERIAL_LIBRARY=$cypress_library" \
    -DBUILD_TESTING=ON "${qt_host_options[@]}"
cmake --build "$build_dir" --parallel "${THREEDRR_JOBS:-2}"

mkdir -p "$work_root/logs"
for binary in reconstruction_gui mobile_connection_test host_progress_test point_cloud_formats_test cloud_cleanup_test manual_alignment_test point_cloud_preview_test mesh_processing_test task_paths_test \
    camera_parameters_test hardware_protocol_test hardware_controls_test \
    dlp_read_timing_test; do
    path="$build_dir/$binary"
    aarch64-linux-gnu-readelf -h "$path" > "$work_root/logs/$binary-elf.txt"
    grep -q 'Machine:.*AArch64' "$work_root/logs/$binary-elf.txt"
done
printf 'AArch64 GUI and test targets built: %s\n' "$build_dir"
