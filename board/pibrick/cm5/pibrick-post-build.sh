#!/usr/bin/env bash
set -euo pipefail

TARGET_DIR="${TARGET_DIR:?TARGET_DIR is not set}"

# Preserve the Raspberry Pi Buildroot board post-build behavior: provide
# a tty1 console. Replace getty with the piBrick installer TUI.
INITTAB="$TARGET_DIR/etc/inittab"
if [[ -f "$INITTAB" ]]; then
    sed -i '/^tty1::/d' "$INITTAB"
    printf '%s\n' 'tty1::respawn:/usr/bin/pibrick-installer-tui' >> "$INITTAB"
elif [[ -d "$TARGET_DIR/etc/systemd" ]]; then
    SERVICE_DIR="$TARGET_DIR/etc/systemd/system"
    mkdir -p "$SERVICE_DIR/multi-user.target.wants"
    cat > "$SERVICE_DIR/pibrick-installer-tui.service" <<'SERVICE'
[Unit]
Description=piBrick Installer TUI
After=systemd-user-sessions.service

[Service]
ExecStart=/usr/bin/pibrick-installer-tui
StandardInput=tty
StandardOutput=tty
StandardError=journal
TTYPath=/dev/tty1
TTYReset=yes
TTYVHangup=yes
Restart=always

[Install]
WantedBy=multi-user.target
SERVICE
    ln -sf ../pibrick-installer-tui.service \
        "$SERVICE_DIR/multi-user.target.wants/pibrick-installer-tui.service"
else
    echo "[piBrick] ERROR: Neither BusyBox inittab nor systemd was found." >&2
    exit 1
fi

# Load the panel driver through Buildroot's existing S11modules service.
mkdir -p "$TARGET_DIR/etc/modules-load.d"

cat > "$TARGET_DIR/etc/modules-load.d/pibrick-panel.conf" <<'EOF'
drm-rp1-dsi
panel-pibrick
EOF

cat > "$TARGET_DIR/etc/modules-load.d/pibrick-wifi.conf" <<'EOF'
brcmfmac
EOF

echo "[piBrick] Configured panel module autoload and installer TUI autostart."
