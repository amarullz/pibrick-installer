#!/usr/bin/env bash
#
# piBrick Installer Build Script
# Builds the panel driver and piBrick Installer TUI into the CM5 image.
#
# Run from the piBrick Installer repository:
#   ./build.sh
#
# Options:
#   --reconfigure   Re-apply pibrick_cm5_defconfig before building.
#   --clean         Clean the Buildroot output before building.
#   --menuconfig    Open the Buildroot menuconfig, then exit without building.
#   --help          Show this help.
#
# The normal build preserves the existing .config and applies any new Kconfig
# defaults with olddefconfig. Use --reconfigure when you intentionally want
# to reset the Buildroot configuration to the project defconfig.

set -Eeuo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

RECONFIGURE=0
CLEAN=0
MENUCONFIG=0

# Buildroot package name (without the package directory).
TUI_PACKAGE="pibrick-installer-tui"

usage() {
    sed -n '3,15p' "$0" | sed 's/^# \{0,1\}//'
}

while (($#)); do
    case "$1" in
        --reconfigure)
            RECONFIGURE=1
            ;;
        --clean)
            CLEAN=1
            ;;
        --menuconfig)
            MENUCONFIG=1
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        *)
            echo "[piBrick] Unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
    shift
done

if [[ ! -f "$SCRIPT_DIR/init.sh" ]]; then
    echo "[piBrick] ERROR: init.sh not found in $SCRIPT_DIR" >&2
    exit 1
fi

# init.sh must be sourced because it prepares and exports the Buildroot
# environment used by this script.
# shellcheck source=./init.sh
source "$SCRIPT_DIR/init.sh"

# Make these paths available to Buildroot post-build/post-image hooks.
export BUILDROOT_DIR PIBRICK_BUILD_OUTPUT O BR2_EXTERNAL

: "${BUILDROOT_DIR:?init.sh did not set BUILDROOT_DIR}"
: "${BR2_EXTERNAL:?init.sh did not set BR2_EXTERNAL}"
: "${O:?init.sh did not set O}"

DEFCONFIG="pibrick_cm5_defconfig"
MAKE_ARGS=(-C "$BUILDROOT_DIR" "O=$O" "BR2_EXTERNAL=$BR2_EXTERNAL")

echo
echo "[piBrick] Buildroot : $BUILDROOT_DIR"
echo "[piBrick] Output    : $O"
echo "[piBrick] External  : $BR2_EXTERNAL"
echo "[piBrick] TUI       : $TUI_PACKAGE (forced rebuild)"
echo

if ((CLEAN)); then
    echo "[piBrick] Cleaning Buildroot output..."
    make "${MAKE_ARGS[@]}" clean
fi

if ((RECONFIGURE)) || [[ ! -f "$O/.config" ]]; then
    if ((RECONFIGURE)); then
        echo "[piBrick] Re-applying $DEFCONFIG (existing configuration will be reset)..."
    else
        echo "[piBrick] Initial configuration: $DEFCONFIG"
    fi
    make "${MAKE_ARGS[@]}" "$DEFCONFIG"
else
    echo "[piBrick] Updating existing Buildroot configuration..."
    make "${MAKE_ARGS[@]}" olddefconfig
fi

if ((MENUCONFIG)); then
    echo "[piBrick] Opening Buildroot menuconfig..."
    make "${MAKE_ARGS[@]}" menuconfig
    echo "[piBrick] menuconfig finished; no image build was started."
    exit 0
fi

# Remove the TUI package build directory so the following full Buildroot
# build recompiles and reinstalls it even when Buildroot would otherwise
# consider the package up to date.
echo
echo "[piBrick] Forcing rebuild of $TUI_PACKAGE..."
make "${MAKE_ARGS[@]}" "${TUI_PACKAGE}-dirclean"

echo
echo "[piBrick] Starting build..."
make "${MAKE_ARGS[@]}"

echo
echo "[piBrick] Build completed."
echo "[piBrick] Generated files:"
echo "  $O/images/rootfs.cpio.gz"
echo "  $O/images/web-rpiboot/"
