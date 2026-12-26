#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
project_root="$(cd "$script_dir/.." && pwd)"
tool_root="$project_root/build/toolchain"
gradle_version="8.13"
gradle_root="$tool_root/gradle-${gradle_version}"
cmdline_tools_archive="commandlinetools-linux-17093898_latest.zip"
cmdline_tools_url="https://dl.google.com/android/repository/${cmdline_tools_archive}"
cmdline_tools_sha1="004febf4fc1c08a429c3a8bb9811ce5b48c69652"

java_home="${JAVA_HOME:-}"
do_bootstrap=0
bootstrap_only=0
tasks=()

usage() {
  cat <<'EOF'
Usage: ./scripts/build-linux.sh [options] [gradle-tasks...]

Options:
  --bootstrap          Ensure Gradle 8.13 and Android SDK 36 toolchain are installed before building.
  --bootstrap-only     Only install/verify Gradle 8.13 and Android SDK 36 toolchain, then exit.
  --java-home <path>   Override JAVA_HOME (requires JDK 17 or newer).
  -h, --help           Show this help message.

Defaults to running: assembleDebug testDebugUnitTest lintDebug
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --bootstrap)
      do_bootstrap=1
      shift
      ;;
    --bootstrap-only)
      do_bootstrap=1
      bootstrap_only=1
      shift
      ;;
    --java-home)
      [[ $# -ge 2 ]] || { echo "Missing value for --java-home" >&2; exit 2; }
      java_home="$2"
      shift 2
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      tasks+=("$1")
      shift
      ;;
  esac
done

if [[ ${#tasks[@]} -eq 0 ]]; then
  tasks=(assembleDebug testDebugUnitTest lintDebug)
fi

if [[ -z "$java_home" ]]; then
  if command -v javac >/dev/null 2>&1; then
    javac_path="$(readlink -f "$(command -v javac)")"
    java_home="$(dirname "$(dirname "$javac_path")")"
  fi
fi

if [[ -z "$java_home" || ! -x "$java_home/bin/java" ]]; then
  echo "Set JAVA_HOME or pass --java-home with a JDK 17 or newer." >&2
  exit 1
fi

export JAVA_HOME="$java_home"
export GRADLE_USER_HOME="$project_root/build/gradle-cache"
export ANDROID_USER_HOME="$project_root/build/android-user"
sdk_root="${ANDROID_HOME:-$tool_root/sdk}"
export ANDROID_HOME="$sdk_root"
export ANDROID_SDK_ROOT="$sdk_root"

download_and_verify() {
  local url="$1"
  local output_path="$2"
  local algo="$3"
  local expected="$4"

  if [[ ! -f "$output_path" ]]; then
    curl -fSL --retry 3 --connect-timeout 30 --max-time 600 "$url" -o "${output_path}.part"
    mv "${output_path}.part" "$output_path"
  fi

  local actual=""
  case "$algo" in
    sha256) actual="$(sha256sum "$output_path" | awk '{print tolower($1)}')" ;;
    sha1)   actual="$(sha1sum "$output_path" | awk '{print tolower($1)}')" ;;
    *) echo "Unsupported hash algorithm: $algo" >&2; exit 1 ;;
  esac

  expected="$(printf '%s' "$expected" | tr '[:upper:]' '[:lower:]')"
  if [[ "$actual" != "$expected" ]]; then
    echo "${algo^^} mismatch for $output_path (expected $expected, got $actual); retained for inspection." >&2
    exit 1
  fi
}

gradle_bin="$gradle_root/bin/gradle"
sdkmanager_bin="$sdk_root/cmdline-tools/latest/bin/sdkmanager"

needs_bootstrap=0
if [[ "$do_bootstrap" -eq 1 ]]; then
  needs_bootstrap=1
elif [[ ! -x "$gradle_bin" || ! -x "$sdkmanager_bin" \
     || ! -d "$sdk_root/platforms/android-36" \
     || ! -d "$sdk_root/build-tools/36.0.0" \
     || ! -d "$sdk_root/platform-tools" ]]; then
  needs_bootstrap=1
fi

if [[ "$needs_bootstrap" -eq 1 ]]; then
  mkdir -p "$tool_root" "$GRADLE_USER_HOME" "$ANDROID_USER_HOME"

  if [[ ! -x "$gradle_bin" ]]; then
    gradle_sha256="$(curl -fsSL --retry 3 "https://services.gradle.org/distributions/gradle-${gradle_version}-bin.zip.sha256" | tr -d '[:space:]')"
    if [[ ! "$gradle_sha256" =~ ^[a-fA-F0-9]{64}$ ]]; then
      echo "Invalid official Gradle checksum response." >&2
      exit 1
    fi
    gradle_zip="$tool_root/gradle-${gradle_version}-bin.zip"
    echo "[build-linux] Downloading Gradle ${gradle_version}..."
    download_and_verify "https://services.gradle.org/distributions/gradle-${gradle_version}-bin.zip" "$gradle_zip" sha256 "$gradle_sha256"
    unzip -q -o "$gradle_zip" -d "$tool_root"
    chmod +x "$gradle_bin"
  fi

  if [[ ! -x "$sdkmanager_bin" ]]; then
    cmdline_zip="$tool_root/${cmdline_tools_archive}"
    echo "[build-linux] Downloading Android cmdline-tools..."
    download_and_verify "$cmdline_tools_url" "$cmdline_zip" sha1 "$cmdline_tools_sha1"
    unpack_dir="$tool_root/commandline-unpack"
    rm -rf "$unpack_dir"
    mkdir -p "$unpack_dir" "$sdk_root/cmdline-tools"
    unzip -q -o "$cmdline_zip" -d "$unpack_dir"
    rm -rf "$sdk_root/cmdline-tools/latest"
    mv "$unpack_dir/cmdline-tools" "$sdk_root/cmdline-tools/latest"
    rm -rf "$unpack_dir"
    chmod +x "$sdkmanager_bin"
  fi

  echo "[build-linux] Accepting Android SDK licenses..."
  set +o pipefail
  yes | "$sdkmanager_bin" --sdk_root="$sdk_root" --licenses >"$tool_root/sdk-licenses.log" 2>&1
  license_rc=$?
  set -o pipefail
  if [[ "$license_rc" -ne 0 ]]; then
    echo "SDK licenses could not be processed (exit $license_rc). See $tool_root/sdk-licenses.log" >&2
    exit 1
  fi

  if [[ ! -d "$sdk_root/platform-tools" || ! -d "$sdk_root/platforms/android-36" || ! -d "$sdk_root/build-tools/36.0.0" ]]; then
    echo "[build-linux] Installing platform-tools, platforms;android-36, build-tools;36.0.0..."
    "$sdkmanager_bin" --sdk_root="$sdk_root" 'platform-tools' 'platforms;android-36' 'build-tools;36.0.0'
  fi

  echo "[build-linux] Toolchain ready at $tool_root (JAVA_HOME=$JAVA_HOME, ANDROID_HOME=$ANDROID_HOME)."
fi

if [[ "$bootstrap_only" -eq 1 ]]; then
  exit 0
fi

network_args=()
proxy_value="${HTTPS_PROXY:-${https_proxy:-${HTTP_PROXY:-${http_proxy:-}}}}"
if [[ -n "$proxy_value" ]]; then
  read -r proxy_host proxy_port proxy_has_auth <<<"$(python3 -c '
import sys, urllib.parse
u = urllib.parse.urlparse(sys.argv[1])
has_auth = "1" if (u.username or u.password) else "0"
print(u.hostname or "", u.port or "", has_auth)
' "$proxy_value")"
  if [[ "$proxy_has_auth" == "1" ]]; then
    echo "Configure authenticated proxies in your private Gradle settings." >&2
    exit 1
  fi
  if [[ -n "$proxy_host" && -n "$proxy_port" ]]; then
    network_args=(
      "-Dhttps.proxyHost=$proxy_host" "-Dhttps.proxyPort=$proxy_port"
      "-Dhttp.proxyHost=$proxy_host" "-Dhttp.proxyPort=$proxy_port"
    )
  fi
fi

cd "$project_root"
exec "$gradle_bin" --no-daemon --console=plain "${network_args[@]}" "${tasks[@]}"
