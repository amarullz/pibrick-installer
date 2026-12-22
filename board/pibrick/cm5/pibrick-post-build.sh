#!/usr/bin/env bash
set -euo pipefail

TARGET_DIR="${TARGET_DIR:?TARGET_DIR is not set}"

# ---------------------------------------------------------------------------
# piBrick Installer TUI autostart
# ---------------------------------------------------------------------------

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
DefaultDependencies=no
After=local-fs.target systemd-udev-trigger.service
Before=basic.target

[Service]
Type=simple
ExecStart=/usr/bin/pibrick-installer-tui
StandardInput=tty
StandardOutput=tty
StandardError=journal
TTYPath=/dev/tty1
TTYReset=yes
TTYVHangup=yes
Restart=always
RestartSec=1

[Install]
WantedBy=sysinit.target
SERVICE

    ln -sf ../pibrick-installer-tui.service \
        "$SERVICE_DIR/multi-user.target.wants/pibrick-installer-tui.service"

else
    echo "[piBrick] ERROR: Neither BusyBox inittab nor systemd was found." >&2
    exit 1
fi

# ---------------------------------------------------------------------------
# Kernel module autoload
# ---------------------------------------------------------------------------

MODULES_DIR="$TARGET_DIR/etc/modules-load.d"
mkdir -p "$MODULES_DIR"

cat > "$MODULES_DIR/pibrick-panel.conf" <<'EOF'
drm-rp1-dsi
panel-pibrick
EOF

cat > "$MODULES_DIR/pibrick-wifi.conf" <<'EOF'
brcmfmac
EOF

# ---------------------------------------------------------------------------
# Broadcom CYW43455 firmware for Raspberry Pi CM5
# ---------------------------------------------------------------------------

FW_DIR="$TARGET_DIR/lib/firmware/brcm"
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
DL_DIR="$PROJECT_DIR/dl/buildroot"

mkdir -p "$FW_DIR" "$DL_DIR"

# CM5-specific firmware binary.
ln -sf ../cypress/cyfmac43455-sdio.bin \
    "$FW_DIR/brcmfmac43455-sdio.raspberrypi,5-compute-module.bin"

# CM5-specific regulatory data.
ln -sf ../cypress/cyfmac43455-sdio.clm_blob \
    "$FW_DIR/brcmfmac43455-sdio.raspberrypi,5-compute-module.clm_blob"

# Download and cache CM5 NVRAM configuration.
NVRAM_FILE="brcmfmac43455-sdio.raspberrypi,5-compute-module.txt"
NVRAM_PATH="$DL_DIR/$NVRAM_FILE"
NVRAM_URL="https://raw.githubusercontent.com/endlessm/linux-firmware/master/brcm/brcmfmac43455-sdio.raspberrypi%2C4-model-b.txt"

# Validate cached file before reusing it.
if [[ ! -s "$NVRAM_PATH" ]] ||
   ! grep -q '^boardtype=' "$NVRAM_PATH" ||
   ! grep -q '^sromrev=' "$NVRAM_PATH"; then

    echo "[piBrick] Downloading CM5 Wi-Fi NVRAM configuration..."

    TMP_FILE="$NVRAM_PATH.tmp"
    rm -f "$TMP_FILE"

    curl -fL --retry 3 "$NVRAM_URL" -o "$TMP_FILE"

    if ! grep -q '^boardtype=' "$TMP_FILE" ||
       ! grep -q '^sromrev=' "$TMP_FILE"; then
        rm -f "$TMP_FILE"
        echo "[piBrick] ERROR: Invalid NVRAM configuration." >&2
        exit 1
    fi

    mv "$TMP_FILE" "$NVRAM_PATH"
fi

install -m 0644 "$NVRAM_PATH" "$FW_DIR/$NVRAM_FILE"

# Generic fallback requested by brcmfmac.
ln -sf "$NVRAM_FILE" \
    "$FW_DIR/brcmfmac43455-sdio.txt"

# Remove SSH daemon autostart to avoid exposing the device to the network before the user has configured Wi-Fi and set a password.
rm -f "$TARGET_DIR/etc/init.d/S50sshd"

# Generate SSH host keys during Buildroot build.
SSH_DIR="$TARGET_DIR/etc/ssh"
mkdir -p "$SSH_DIR"
chmod 0700 "$SSH_DIR"
if [[ ! -f "$SSH_DIR/ssh_host_ed25519_key" ]]; then
    echo "[piBrick] Generating SSH ED25519 host key..."
    ssh-keygen -q -t ed25519 -N "" \
        -f "$SSH_DIR/ssh_host_ed25519_key"
fi
if [[ ! -f "$SSH_DIR/ssh_host_rsa_key" ]]; then
    echo "[piBrick] Generating SSH RSA host key..."
    ssh-keygen -q -t rsa -b 3072 -N "" \
        -f "$SSH_DIR/ssh_host_rsa_key"
fi
chmod 0600 "$SSH_DIR"/ssh_host_*_key
chmod 0644 "$SSH_DIR"/ssh_host_*.pub
echo "[piBrick] SSH host keys generated."


echo "[piBrick] Configured:"
echo "[piBrick]   - Installer TUI autostart"
echo "[piBrick]   - Panel module autoload"
echo "[piBrick]   - Wi-Fi module autoload"
echo "[piBrick]   - CM5 CYW43455 firmware"
