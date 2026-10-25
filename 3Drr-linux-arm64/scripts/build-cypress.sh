#!/usr/bin/env bash
set -euo pipefail
script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
arm64_root="$(cd "$script_dir/.." && pwd)"
work_root="${THREEDRR_WORK_ROOT:-$HOME/3drr-arm64}"
export THREEDRR_SYSROOT="${THREEDRR_SYSROOT:-$work_root/sysroot}"
build_dir="$work_root/build/cypress"
prefix="$work_root/stage/cypress"
mkdir -p "$work_root/logs"
cmake -S "$arm64_root/cmake/cypress" -B "$build_dir" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$arm64_root/cmake/toolchains/jetson-aarch64.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix"
cmake --build "$build_dir" --parallel "${THREEDRR_JOBS:-2}"
cmake --install "$build_dir"
aarch64-linux-gnu-readelf -h "$prefix/lib/libcyusbserial.so.1" | tee "$work_root/logs/cypress-elf.txt"
grep -q 'Machine:.*AArch64' "$work_root/logs/cypress-elf.txt"
aarch64-linux-gnu-readelf -d "$prefix/lib/libcyusbserial.so.1" | tee "$work_root/logs/cypress-needed.txt"
aarch64-linux-gnu-nm -D --defined-only "$prefix/lib/libcyusbserial.so.1" > "$work_root/logs/cypress-symbols.txt"
for symbol in CyLibraryInit CyLibraryExit CyGetListofDevices CyGetDeviceInfo CyOpen CyClose \
    CySetGpioValue CyGetGpioValue CySetI2cConfig CyI2cReset CyI2cWrite CyI2cRead; do
    if ! awk '{print $3}' "$work_root/logs/cypress-symbols.txt" | grep -qx "$symbol"; then
        printf 'Missing SDK symbol: %s\n' "$symbol" >&2
        exit 1
    fi
done
printf 'ARM64 Cypress staged at %s; run bin/cypress_smoke on Jetson.\n' "$prefix"
