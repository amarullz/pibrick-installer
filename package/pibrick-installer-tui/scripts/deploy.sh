#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"

if [[ $# -lt 1 || $# -gt 2 ]]; then
    echo "Usage: $0 user@host [remote-path]" >&2
    echo "Example: $0 root@192.168.1.50 /usr/local/bin/pibrick-installer-tui" >&2
    exit 2
fi

REMOTE="$1"
REMOTE_PATH="${2:-/usr/local/bin/pibrick-installer-tui}"
LOCAL_BIN="$PROJECT_DIR/build/aarch64/pibrick-installer-tui"

if [[ ! -x "$LOCAL_BIN" ]]; then
    echo "ARM64 binary not found: $LOCAL_BIN" >&2
    echo "Build it first: ./scripts/build.sh --aarch64" >&2
    exit 1
fi

ssh "$REMOTE" "mkdir -p -- '$(dirname -- "$REMOTE_PATH")'"
scp "$LOCAL_BIN" "$REMOTE:$REMOTE_PATH"
ssh "$REMOTE" "chmod 0755 -- '$REMOTE_PATH'"
echo "Deployed to $REMOTE:$REMOTE_PATH"
