#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
arm64_root="$(cd -- "$script_dir/.." && pwd)"
repo_root="$(cd -- "$arm64_root/.." && pwd)"
work_root="${THREEDRR_WORK_ROOT:-$HOME/3drr-arm64}"
sysroot="${THREEDRR_SYSROOT:-$work_root/sysroot}"
cypress_library="$work_root/stage/cypress/lib/libcyusbserial.so.1.0.0"
export THREEDRR_SYSROOT="$sysroot"
export THREEDRR_EXTRA_FIND_ROOTS="$sysroot/opt/pylon"

configure_and_build() {
    local name="$1"
    local source="$2"
    local build_dir="$work_root/build/$name"
    cmake -S "$source" -B "$build_dir" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$arm64_root/cmake/toolchains/jetson-aarch64.cmake" \
        -DCMAKE_SYSROOT="$sysroot" -DCMAKE_BUILD_TYPE=Release \
        "-DCYUSB_SERIAL_LIBRARY=$cypress_library" \
        "-DOpenCV_DIR=$sysroot/usr/lib/cmake/opencv4" \
        -DBUILD_SAMPLE=OFF
    cmake --build "$build_dir" --parallel "${THREEDRR_JOBS:-2}"
}

test -f "$cypress_library"
test -f "$sysroot/opt/pylon/share/pylon/cmake/pylon-config.cmake"
configure_and_build static_scan "$repo_root/applications/static_scan"
configure_and_build rotary_scan "$repo_root/applications/rotary_scan"
configure_and_build t16_capture "$repo_root/applications/PST16_CyclicGC/cpp"

mkdir -p "$work_root/logs"
for binary in "$work_root/build/static_scan/static_scan" \
    "$work_root/build/rotary_scan/rotary_scan" \
    "$work_root/build/rotary_scan/online_scan" \
    "$work_root/build/t16_capture/capture_once"; do
    name="$(basename "$binary")"
    aarch64-linux-gnu-readelf -h "$binary" > "$work_root/logs/$name-elf.txt"
    grep -q 'Machine:.*AArch64' "$work_root/logs/$name-elf.txt"
done
printf 'AArch64 scan targets built under %s/build\n' "$work_root"
