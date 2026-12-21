#!/usr/bin/env bash
#
# piBrick Installer TUI development environment
#
# Load this file into the current shell:
#   source scripts/envsetup.sh
#
# Running it as a child process cannot change the parent shell's prompt,
# working directory, or aliases.

# Resolve the project root from this script's location.
_PIBRICK_TUI_ENV_FILE="${BASH_SOURCE[0]}"
_PIBRICK_TUI_ROOT="$(cd -- "$(dirname -- "$_PIBRICK_TUI_ENV_FILE")/.." && pwd)"

if [[ ! -d "$_PIBRICK_TUI_ROOT/src" || ! -d "$_PIBRICK_TUI_ROOT/scripts" ]]; then
    printf 'piBrick TUI: unable to locate project root from %s\n' "$_PIBRICK_TUI_ENV_FILE" >&2
    unset _PIBRICK_TUI_ENV_FILE _PIBRICK_TUI_ROOT
    return 1 2>/dev/null || exit 1
fi

# Keep the project root available to helper functions and move into it.
export PIBRICK_TUI_ROOT="$_PIBRICK_TUI_ROOT"
cd -- "$PIBRICK_TUI_ROOT" || {
    printf 'piBrick TUI: cannot enter project directory: %s\n' "$PIBRICK_TUI_ROOT" >&2
    unset _PIBRICK_TUI_ENV_FILE _PIBRICK_TUI_ROOT
    return 1 2>/dev/null || exit 1
}

# Build shortcuts. All non-Buildroot compilation goes through scripts/build.sh.
alias build='./scripts/build.sh'
alias build-arm='./scripts/build.sh --aarch64'
alias build-arm-dynamic='./scripts/build.sh --aarch64 --dynamic'
alias build-native='./scripts/build.sh --native'

# Run the native standalone build.
alias run='sudo ./build/native/pibrick-installer-tui'

# Simulated eMMC/NVMe devices (loop-backed; requires sudo to start/stop).
# Each device can be activated or stopped independently.
alias sim-emmc='sudo "$PIBRICK_TUI_ROOT/scripts/devices.sh" start emmc'
alias sim-nvme='sudo "$PIBRICK_TUI_ROOT/scripts/devices.sh" start nvme'
alias sim-both='sudo "$PIBRICK_TUI_ROOT/scripts/devices.sh" start both'
alias sim-status='"$PIBRICK_TUI_ROOT/scripts/devices.sh" status'
alias sim-stop='sudo "$PIBRICK_TUI_ROOT/scripts/devices.sh" stop both'
alias sim-stop-emmc='sudo "$PIBRICK_TUI_ROOT/scripts/devices.sh" stop emmc'
alias sim-stop-nvme='sudo "$PIBRICK_TUI_ROOT/scripts/devices.sh" stop nvme'

# Deployment helper; pass the SSH destination and optional deploy arguments.
deploy() {
    "$PIBRICK_TUI_ROOT/scripts/deploy.sh" "$@"
}

# Open the project source directory.
csrc() {
    cd "$PIBRICK_TUI_ROOT/src"
}

# Short prompt while this environment is active.
if [[ $- == *i* ]]; then
    export _PIBRICK_TUI_OLD_PS1="${PS1-}"
    export PS1='\u@\h:pibrick-tui\$ '
fi

printf 'piBrick TUI environment loaded: %s\n' "$PIBRICK_TUI_ROOT"
printf 'Aliases: build, build-arm, build-arm-dynamic, build-native, run, deploy, csrc\n'
printf 'Device simulator: sim-emmc, sim-nvme, sim-both, sim-status, sim-stop, sim-stop-emmc, sim-stop-nvme\n'

unset _PIBRICK_TUI_ENV_FILE _PIBRICK_TUI_ROOT
