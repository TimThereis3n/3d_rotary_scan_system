#!/usr/bin/env bash
# Extend the base sysroot with reconstruction dependencies already on Jetson.
set -euo pipefail
script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
work_root="${THREEDRR_WORK_ROOT:-$HOME/3drr-arm64}"
sysroot="$work_root/sysroot"
target="${1:-jetson}"
test -d "$sysroot/usr/include"
export RSYNC_RSH='ssh -o BatchMode=yes -o ConnectTimeout=10'
# TensorRT/cuDNN, browser engines and GPU driver binaries are not used by
# the current CPU reconstruction path. Do not copy those multi-GB packages.
rsync -azR --stats --exclude='libnvinfer*' --exclude='libcudnn*' \
    --exclude='libLLVM*' --exclude='libwebkit*' --exclude='nvidia/' --exclude='tegra/' \
    "$target:/usr/lib/aarch64-linux-gnu" "$target:/usr/lib/cmake" \
    "$target:/usr/lib/pkgconfig" "$target:/usr/share/pkgconfig" \
    "$target:/usr/share/eigen3" \
    "$target:/etc/alternatives" "$sysroot/"
rsync -azR --stats "$target:/usr/lib/libopencv*" "$sysroot/"
rsync -azR --stats "$target:/usr/lib/libOpenNI.so*" "$sysroot/"
rsync -azR --stats "$target:/opt/pylon/include" \
    "$target:/opt/pylon/share/pylon/cmake" \
    "$target:/opt/pylon/lib/libpylonbase.so*" \
    "$target:/opt/pylon/lib/libpylonutility.so*" \
    "$target:/opt/pylon/lib/libGenApi_gcc_v3_5_Basler_pylon_v1.so" \
    "$target:/opt/pylon/lib/libGCBase_gcc_v3_5_Basler_pylon_v1.so" \
    "$target:/opt/pylon/lib/libLog_gcc_v3_5_Basler_pylon_v1.so" \
    "$target:/opt/pylon/lib/libMathParser_gcc_v3_5_Basler_pylon_v1.so" \
    "$target:/opt/pylon/lib/libXmlParser_gcc_v3_5_Basler_pylon_v1.so" \
    "$target:/opt/pylon/lib/libNodeMapData_gcc_v3_5_Basler_pylon_v1.so" \
    "$sysroot/"
# Ubuntu's /lib is a link to usr/lib. Represent it locally if the base
# package manifest did not already create a real /lib directory.
if test ! -e "$sysroot/lib"; then
    ln -s usr/lib "$sysroot/lib"
elif test -d "$sysroot/lib" && ! test -L "$sysroot/lib"; then
    rsync -a "$sysroot/usr/lib/" "$sysroot/lib/"
fi
python3 "$script_dir/relocate-sysroot.py" "$sysroot"
printf 'Reconstruction dependencies synchronized: %s\n' "$sysroot"
