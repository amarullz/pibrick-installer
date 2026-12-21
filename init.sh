
#!/usr/bin/env bash
#
# piBrick Installer environment initializer
#
# Usage:
#   source ./init.sh
#
# Automatically bootstraps Buildroot when it is not available.
# Buildroot archives are cached in /dl/buildroot.
# Buildroot source is extracted into /work.
# Build output is stored in /output.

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
    local archive archive_url temp_dir temp_archive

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

    # Create runtime workspace directories.
    mkdir -p \
        "$PIBRICK_DL_DIR" \
        "$BR2_DL_DIR" \
        "$PIBRICK_WORK_DIR" \
        "$PIBRICK_OUTPUT_DIR" || {
            echo "[piBrick] ERROR: Cannot create workspace directories." >&2
            return 1
        }

    # Bootstrap Buildroot if it is not already available.
    if [[ ! -f "$BUILDROOT_DIR/Makefile" ]]; then

        # Do not overwrite an existing but incomplete source directory.
        if [[ -e "$BUILDROOT_DIR" ]]; then
            echo "[piBrick] ERROR: Buildroot directory exists but is incomplete:" >&2
            echo "  $BUILDROOT_DIR" >&2
            echo "[piBrick] Remove or repair this directory before continuing." >&2
            return 1
        fi

        archive="$BR2_DL_DIR/buildroot-${buildroot_version}.tar.gz"
        archive_url="https://buildroot.org/downloads/buildroot-${buildroot_version}.tar.gz"

        echo
        echo "[piBrick] Buildroot ${buildroot_version} not found."
        echo "[piBrick] Preparing Buildroot source..."

        # Validate an existing cached archive.
        if [[ -f "$archive" ]]; then
            if tar -tzf "$archive" >/dev/null 2>&1; then
                echo "[piBrick] Using cached archive: $archive"
            else
                echo "[piBrick] Cached archive is invalid. Downloading again..."
                rm -f "$archive"
            fi
        fi

        # Download if the archive is not cached.
        if [[ ! -f "$archive" ]]; then
            echo "[piBrick] Downloading Buildroot ${buildroot_version}..."
            echo "  $archive_url"

            temp_archive="${archive}.part.$$"
            rm -f "$temp_archive"

            if command -v curl >/dev/null 2>&1; then
                if ! curl -fL --retry 3 \
                    -o "$temp_archive" "$archive_url"; then
                    rm -f "$temp_archive"
                    echo "[piBrick] ERROR: Buildroot download failed." >&2
                    return 1
                fi
            elif command -v wget >/dev/null 2>&1; then
                if ! wget -O "$temp_archive" "$archive_url"; then
                    rm -f "$temp_archive"
                    echo "[piBrick] ERROR: Buildroot download failed." >&2
                    return 1
                fi
            else
                echo "[piBrick] ERROR: curl or wget is required to download Buildroot." >&2
                return 1
            fi

            # Verify the downloaded archive before caching it.
            if ! tar -tzf "$temp_archive" >/dev/null 2>&1; then
                rm -f "$temp_archive"
                echo "[piBrick] ERROR: Downloaded Buildroot archive is invalid." >&2
                return 1
            fi

            mv -- "$temp_archive" "$archive" || {
                rm -f "$temp_archive"
                echo "[piBrick] ERROR: Cannot cache Buildroot archive." >&2
                return 1
            }

            echo "[piBrick] Buildroot archive cached."
        fi

        # Extract into a temporary directory first.
        temp_dir="$(mktemp -d "$PIBRICK_WORK_DIR/.buildroot-${buildroot_version}.XXXXXX")" || {
            echo "[piBrick] ERROR: Cannot create extraction directory." >&2
            return 1
        }

        echo "[piBrick] Extracting Buildroot..."

        if ! tar -xzf "$archive" -C "$temp_dir"; then
            rm -rf -- "$temp_dir"
            echo "[piBrick] ERROR: Buildroot extraction failed." >&2
            return 1
        fi

        # Verify the expected source tree.
        if [[ ! -f "$temp_dir/buildroot-${buildroot_version}/Makefile" ]]; then
            rm -rf -- "$temp_dir"
            echo "[piBrick] ERROR: Extracted Buildroot source is incomplete." >&2
            return 1
        fi

        # Move the verified source tree into its final location.
        if ! mv -- "$temp_dir/buildroot-${buildroot_version}" "$BUILDROOT_DIR"; then
            rm -rf -- "$temp_dir"
            echo "[piBrick] ERROR: Cannot install Buildroot source tree." >&2
            return 1
        fi

        rm -rf -- "$temp_dir"

        echo "[piBrick] Buildroot ${buildroot_version} initialized."
    else
        echo "[piBrick] Buildroot ${buildroot_version} already available."
    fi

    # Validate project workspace.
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
        echo "[piBrick] Initialization failed. Fix the missing project files." >&2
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
