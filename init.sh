#!/usr/bin/env bash
#
# piBrick Installer environment initializer
#
# Usage:
#   source ./init.sh
#
# This script only exports environment variables and validates the workspace.
# It does not create, download, clone, extract, copy, modify, or delete files.

# Buildroot rejects PATH entries containing whitespace.
PIBRICK_CLEAN_PATH="$(
    printf '%s' "$PATH" |
    tr ':' '\n' |
    grep -v '[[:space:]]' |
    paste -sd ':' -
)"
if [[ "$PATH" != "$PIBRICK_CLEAN_PATH" ]]; then
    export PATH="$PIBRICK_CLEAN_PATH"
    echo "[piBrick] Removed PATH entries containing whitespace."
fi

_pibrick_init_main() {
    if [[ -z "${BASH_VERSION:-}" ]]; then
        echo "[piBrick] ERROR: source init.sh from Bash." >&2
        return 1
    fi

    local script_dir buildroot_version
    script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)" || return 1
    buildroot_version="${PIBRICK_BUILDROOT_VERSION:-2026.11}"

    export PIBRICK_PROJECT_DIR="$script_dir"
    export PIBRICK_DL_DIR="${PIBRICK_DL_DIR:-$script_dir/dl}"
    export PIBRICK_WORK_DIR="${PIBRICK_WORK_DIR:-$script_dir/work}"
    export PIBRICK_OUTPUT_DIR="${PIBRICK_OUTPUT_DIR:-$script_dir/output}"
    export PIBRICK_BUILDROOT_VERSION="$buildroot_version"

    export BUILDROOT_DIR="$PIBRICK_WORK_DIR/buildroot-${buildroot_version}"
    export BR2_EXTERNAL="$PIBRICK_PROJECT_DIR"
    export BR2_DL_DIR="$PIBRICK_DL_DIR/buildroot"
    export PIBRICK_BUILD_OUTPUT="$PIBRICK_OUTPUT_DIR/buildroot"
    export O="$PIBRICK_BUILD_OUTPUT"

    local required_paths=(
        "$BUILDROOT_DIR/Makefile"
        "$BR2_EXTERNAL/external.desc"
        "$BR2_EXTERNAL/Config.in"
        "$BR2_EXTERNAL/external.mk"
        "$BR2_EXTERNAL/configs/pibrick_cm5_defconfig"
        "$BR2_EXTERNAL/package/pibrick-panel/Config.in"
        "$BR2_EXTERNAL/package/pibrick-panel/pibrick-panel.mk"
        "$BR2_EXTERNAL/package/pibrick-panel/src/Makefile"
        "$BR2_EXTERNAL/package/pibrick-panel/src/panel-pibrick.c"
        "$BR2_EXTERNAL/package/pibrick-installer-tui/Config.in"
        "$BR2_EXTERNAL/package/pibrick-installer-tui/pibrick-installer-tui.mk"
        "$BR2_EXTERNAL/package/pibrick-installer-tui/src/installer_tui.c"
        "$BR2_EXTERNAL/board/pibrick/cm5/pibrick-installer.dts"
        "$BR2_EXTERNAL/board/pibrick/cm5/pibrick-post-build.sh"
        "$BR2_EXTERNAL/board/pibrick/cm5/pibrick-post-image.sh"
        "$BR2_EXTERNAL/board/pibrick/cm5/linux.fragment"
    )

    local missing=0
    local path
    for path in "${required_paths[@]}"; do
        if [[ ! -e "$path" ]]; then
            echo "[piBrick] ERROR: Missing required workspace path: $path" >&2
            missing=1
        fi
    done

    if ((missing)); then
        echo "[piBrick] Initialization failed. No files were created or changed." >&2
        return 1
    fi

    if ! grep -Fq 'package/pibrick-panel/Config.in' "$BR2_EXTERNAL/Config.in" ||
       ! grep -Fq 'package/pibrick-installer-tui/Config.in' "$BR2_EXTERNAL/Config.in"; then
        echo "[piBrick] ERROR: Config.in does not register both piBrick packages." >&2
        return 1
    fi

    if ! grep -Fq 'wildcard $(BR2_EXTERNAL_PIBRICK_PATH)/package/*/*.mk' "$BR2_EXTERNAL/external.mk"; then
        echo "[piBrick] ERROR: external.mk is missing the package wildcard include." >&2
        return 1
    fi

    if [[ ! -x "$BR2_EXTERNAL/board/pibrick/cm5/pibrick-post-build.sh" ||
          ! -x "$BR2_EXTERNAL/board/pibrick/cm5/pibrick-post-image.sh" ]]; then
        echo "[piBrick] ERROR: Buildroot hook scripts must be executable." >&2
        return 1
    fi

    echo
    echo "[piBrick] Environment initialized and workspace validated."
    echo "  Project       : $PIBRICK_PROJECT_DIR"
    echo "  Buildroot     : $BUILDROOT_DIR"
    echo "  External tree : $BR2_EXTERNAL"
    echo "  Download cache: $BR2_DL_DIR"
    echo "  Build output  : $O"
    echo
}

_pibrick_init_main
_pibrick_status=$?
unset -f _pibrick_init_main
if [[ $_pibrick_status -ne 0 ]]; then
    unset _pibrick_status
    return 1 2>/dev/null || exit 1
fi
unset _pibrick_status
