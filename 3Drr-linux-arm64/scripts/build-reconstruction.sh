#!/usr/bin/env bash
# Cross-build a source snapshot on WSL's Linux filesystem.
set -euo pipefail
script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
arm64_root="$(cd "$script_dir/.." && pwd)"
repo_root="$(cd "$arm64_root/.." && pwd)"
work_root="${THREEDRR_WORK_ROOT:-$HOME/3drr-arm64}"
export THREEDRR_SYSROOT="${THREEDRR_SYSROOT:-$work_root/sysroot}"
source_root="$work_root/source"
build_dir="$work_root/build/reconstruction"
mkdir -p "$source_root/applications/reconstruction_cpp" "$work_root/logs"
rsync -a --exclude='build/' --exclude='reports/' --exclude='results/' \
    --include='*/' --include='*.cpp' --include='*.cu' --include='*.h' --include='CMakeLists.txt' \
    --exclude='*' \
    "$repo_root/applications/reconstruction_cpp/" "$source_root/applications/reconstruction_cpp/"
rsync -a "$repo_root/applications/capture_completion.h" "$source_root/applications/"
# Keep __FILE__ relative so target defaults never point into the WSL source tree.
cmake -S "$source_root/applications/reconstruction_cpp" -B "$build_dir" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$arm64_root/cmake/toolchains/jetson-aarch64.cmake" \
    "-DCMAKE_CXX_FLAGS=-ffile-prefix-map=$source_root/applications/reconstruction_cpp=." \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DRECONSTRUCTION_REQUIRE_PCL=ON \
    -DOpenCV_DIR="$THREEDRR_SYSROOT/usr/lib/cmake/opencv4" \
    -DPCL_DIR="$THREEDRR_SYSROOT/usr/lib/aarch64-linux-gnu/cmake/pcl" \
    -DEigen3_DIR="$THREEDRR_SYSROOT/usr/share/eigen3/cmake" \
    -DHDF5_C_INCLUDE_DIR="$THREEDRR_SYSROOT/usr/include/hdf5/serial" \
    -DHDF5_hdf5_LIBRARY_RELEASE="$THREEDRR_SYSROOT/usr/lib/aarch64-linux-gnu/libhdf5_serial.so"
cmake --build "$build_dir" --parallel "${THREEDRR_JOBS:-2}"
aarch64-linux-gnu-readelf -h "$build_dir/ICP_reconstruction" | tee "$work_root/logs/reconstruction-elf.txt"
grep -q 'Machine:.*AArch64' "$work_root/logs/reconstruction-elf.txt"
aarch64-linux-gnu-readelf -d "$build_dir/ICP_reconstruction" | tee "$work_root/logs/reconstruction-needed.txt"
