#!/usr/bin/env bash
# Deploy into the SSH user's home; never install system libraries or open a DLP.
set -euo pipefail
work_root="${THREEDRR_WORK_ROOT:-$HOME/3drr-arm64}"
target="${1:-jetson}"
prefix="$work_root/stage/cypress"
test -x "$prefix/bin/cypress_smoke"
ssh -n -o BatchMode=yes "$target" 'mkdir -p "$HOME/3drr-arm64-validation/cypress"'
rsync -az -e 'ssh -o BatchMode=yes' "$prefix/" "$target:3drr-arm64-validation/cypress/"
ssh -o BatchMode=yes "$target" bash -s <<'REMOTE' | tee "$work_root/logs/cypress-target-smoke.log"
set -eu
cd "$HOME/3drr-arm64-validation/cypress"
file lib/libcyusbserial.so.1.0.0 bin/cypress_smoke
ldd bin/cypress_smoke
timeout 20 ./bin/cypress_smoke
REMOTE
