#!/usr/bin/env bash
set -e

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
TUI_DIR="$ROOT_DIR/package/pibrick-installer-tui"
ENVSETUP="$TUI_DIR/scripts/envsetup.sh"

if [[ ! -f "$ENVSETUP" ]]; then
    echo "Error: envsetup.sh not found: $ENVSETUP"
    exit 1
fi

cd "$TUI_DIR"

exec bash --rcfile <(
    printf '[[ -f ~/.bashrc ]] && source ~/.bashrc\n'
    printf 'source %q\n' "$ENVSETUP"
) -i