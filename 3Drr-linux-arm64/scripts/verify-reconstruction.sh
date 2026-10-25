#!/usr/bin/env bash
# Run the existing synthetic tests on Jetson, never on the x86 host.
set -euo pipefail
work_root="${THREEDRR_WORK_ROOT:-$HOME/3drr-arm64}"
target="${1:-jetson}"
binary="$work_root/build/reconstruction/ICP_reconstruction"
test -x "$binary"
mkdir -p "$work_root/logs"
ssh -n -o BatchMode=yes "$target" 'mkdir -p "$HOME/3drr-arm64-validation/reconstruction"'
rsync -az -e 'ssh -o BatchMode=yes' "$binary" "$target:3drr-arm64-validation/reconstruction/"
ssh -o BatchMode=yes "$target" bash -s <<'REMOTE' | tee "$work_root/logs/reconstruction-target-tests.log"
set -euo pipefail
cd "$HOME/3drr-arm64-validation/reconstruction"
file ./ICP_reconstruction
dependencies="$(ldd ./ICP_reconstruction)"
printf '%s\n' "$dependencies"
if printf '%s\n' "$dependencies" | grep -q 'not found'; then
    exit 1
fi
timeout 60 ./ICP_reconstruction --pipeline-self-test --output reports/pipeline_tests
timeout 180 ./ICP_reconstruction --registration-self-test
timeout 180 ./ICP_reconstruction --scan-self-test --output reports/recovery_tests
REMOTE
