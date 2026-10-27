#!/usr/bin/env bash
# Platform entry. Preserve legacy toolchain/source/cache locations during migration.
set -euo pipefail
entry_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd -- "$entry_dir/.." && pwd)"
if test "$#" -eq 0 || test "$1" = --help; then
    cat <<'HELP'
Usage: bash Linux-aarch64/run.sh [--check] COMMAND [SCRIPT_ARGUMENTS...]
Commands:
  sync-sysroot sync-reconstruction
  build-cypress build-reconstruction build-gui build-scanners
  verify-cypress verify-reconstruction deploy-gui verify-gui
--check prints the resolved script without executing it.
Legacy implementation: 3Drr-linux-arm64/scripts/. Shared sources: applications/, drivers/.
Deploy/verify commands contact the configured target; build commands run in WSL/Linux.
HELP
    exit 0
fi
check_only=false
if test "$1" = --check; then check_only=true; shift; fi
command_name="${1:-}"
case "$command_name" in
    sync-sysroot|sync-reconstruction|build-cypress|build-reconstruction|build-gui|build-scanners|verify-cypress|verify-reconstruction|deploy-gui|verify-gui) ;;
    *) printf 'Unknown platform command: %s\n' "$command_name" >&2; exit 2 ;;
esac
shift
script="$repo_root/3Drr-linux-arm64/scripts/$command_name.sh"
test -f "$script" || { printf 'Missing platform implementation: %s\n' "$script" >&2; exit 1; }
if "$check_only"; then printf '%s\n' "$script"; exit 0; fi
exec bash "$script" "$@"
