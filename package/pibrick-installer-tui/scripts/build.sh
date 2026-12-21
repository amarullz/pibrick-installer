#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"
SRC_FILE="$PROJECT_DIR/src/installer_tui.c"

ARCH="native"
CC_OVERRIDE=""
CLEAN=0
LINK_MODE="auto"

usage() {
    cat <<'USAGE'
Usage: ./scripts/build.sh [options]

Options:
  --native              Build for the current host (default)
  --aarch64             Cross-compile for 64-bit ARM Linux (static by default)
  --cc COMPILER         Use a specific C compiler
  --static              Link a static executable
  --dynamic             Use normal dynamic linking
  --clean               Remove this target's build directory before building
  -h, --help            Show this help

All standalone build artifacts are written under ./build/<target>/.
The Buildroot package build is independent and is not affected by this script.

Examples:
  ./scripts/build.sh
  ./scripts/build.sh --aarch64
  ./scripts/build.sh --aarch64 --dynamic
  ./scripts/build.sh --aarch64 --cc /opt/toolchain/bin/aarch64-linux-gnu-gcc
  ./scripts/build.sh --aarch64 --clean
USAGE
}

while (($#)); do
    case "$1" in
        --native) ARCH="native"; shift ;;
        --aarch64) ARCH="aarch64"; shift ;;
        --static) LINK_MODE="static"; shift ;;
        --dynamic) LINK_MODE="dynamic"; shift ;;
        --cc)
            [[ $# -ge 2 ]] || { echo "Missing value for --cc" >&2; exit 2; }
            CC_OVERRIDE="$2"; shift 2 ;;
        --clean) CLEAN=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

if [[ -n "$CC_OVERRIDE" ]]; then
    CC="$CC_OVERRIDE"
elif [[ "$ARCH" == "aarch64" ]]; then
    CC="aarch64-linux-gnu-gcc"
else
    CC="gcc"
fi

if ! command -v "$CC" >/dev/null 2>&1 && [[ ! -x "$CC" ]]; then
    echo "Compiler not found: $CC" >&2
    if [[ "$ARCH" == "aarch64" ]]; then
        echo "Install it with: sudo apt install gcc-aarch64-linux-gnu" >&2
    fi
    exit 1
fi

if [[ ! -f "$SRC_FILE" ]]; then
    echo "Source file not found: $SRC_FILE" >&2
    exit 1
fi

BUILD_DIR="$PROJECT_DIR/build/$ARCH"
BINARY="$BUILD_DIR/pibrick-installer-tui"

if ((CLEAN)); then
    rm -rf -- "$BUILD_DIR"
fi
mkdir -p -- "$BUILD_DIR"

CFLAGS_STR="${CFLAGS:--O2 -Wall -Wextra -std=c11}"
LDFLAGS_STR="${LDFLAGS:-}"
if [[ "$LINK_MODE" == "static" || ( "$LINK_MODE" == "auto" && "$ARCH" == "aarch64" ) ]]; then
    LDFLAGS_STR="${LDFLAGS_STR:+$LDFLAGS_STR }-static"
fi
# Intentional word splitting allows conventional space-separated compiler flags.
read -r -a CFLAGS_ARRAY <<< "$CFLAGS_STR"
read -r -a LDFLAGS_ARRAY <<< "$LDFLAGS_STR"
read -r -a CPPFLAGS_ARRAY <<< "${CPPFLAGS:-}"
if [[ "$ARCH" == "native" ]]; then
    # Host-native builds use the stable aliases created by scripts/devices.sh.
    # The aliases resolve to dynamically allocated loop devices.
    CPPFLAGS_ARRAY+=("-DPIBRICK_TUI_DISABLE_MOUSE" "-DPIBRICK_TUI_NATIVE")
fi

printf 'Project : %s\n' "$PROJECT_DIR"
printf 'Target  : %s\n' "$ARCH"
printf 'Compiler: %s\n' "$CC"
printf 'Linking : %s\n' "${LDFLAGS_STR:--default}"
printf 'Output  : %s\n' "$BINARY"

"$CC" \
    "${CPPFLAGS_ARRAY[@]}" \
    "${CFLAGS_ARRAY[@]}" \
    "$SRC_FILE" \
    "${LDFLAGS_ARRAY[@]}" \
    -o "$BINARY"

chmod 0755 "$BINARY"
file "$BINARY"
echo "Build complete."
