#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
PROJECT_DIR="$(cd -- "$SCRIPT_DIR/../../.." && pwd -P)"
BINARIES_DIR="${BINARIES_DIR:?BINARIES_DIR is not set}"

FIRMWARE_DIR="$BINARIES_DIR/rpi-firmware"
CMDLINE_SOURCE="$FIRMWARE_DIR/cmdline.txt"
INITRAMFS="$BINARIES_DIR/rootfs.cpio.gz"
KERNEL="$BINARIES_DIR/Image"
DTB="$BINARIES_DIR/bcm2712-rpi-cm5-cm5io.dtb"
OVERLAY_SOURCE="$PROJECT_DIR/board/pibrick/cm5/pibrick-installer.dts"
OVERLAY_OUTPUT="$FIRMWARE_DIR/overlays/pibrick-installer.dtbo"
BOOTFS_DIR="$BINARIES_DIR/pibrick-bootfs"
BOOT_IMG="$BINARIES_DIR/boot.img"
DTC="$BINARIES_DIR/../host/bin/dtc"
MKFS_FAT="$BINARIES_DIR/../host/sbin/mkfs.fat"
MCOPY="$BINARIES_DIR/../host/bin/mcopy"

echo "[piBrick] Preparing CM5 RAM-disk boot image..."

for path in "$FIRMWARE_DIR" "$CMDLINE_SOURCE" "$INITRAMFS" "$KERNEL" "$DTB" "$OVERLAY_SOURCE"; do
    [[ -e "$path" ]] || {
        echo "[piBrick] ERROR: Required input is missing: $path" >&2
        exit 1
    }
done

for tool in "$DTC" "$MKFS_FAT" "$MCOPY"; do
    [[ -x "$tool" ]] || {
        echo "[piBrick] ERROR: Required host tool is missing: $tool" >&2
        exit 1
    }
done

# Compile the piBrick display overlay into the firmware overlay directory.
mkdir -p "$FIRMWARE_DIR/overlays"
"$DTC" -@ -I dts -O dtb -o "$OVERLAY_OUTPUT" "$OVERLAY_SOURCE"

# Build a self-contained FAT filesystem. Keep the upstream Raspberry Pi
# firmware files, then add the Buildroot kernel, initramfs, CM5 DTB and overlay.
rm -rf "$BOOTFS_DIR"
mkdir -p "$BOOTFS_DIR"
cp -a "$FIRMWARE_DIR/." "$BOOTFS_DIR/"

install -m 0644 "$KERNEL" "$BOOTFS_DIR/Image"
install -m 0644 "$INITRAMFS" "$BOOTFS_DIR/rootfs.cpio.gz"
install -m 0644 "$DTB" "$BOOTFS_DIR/bcm2712-rpi-cm5-cm5io.dtb"

if [[ -f "$BINARIES_DIR/bcm2712-rpi-cm5l-cm5io.dtb" ]]; then
    install -m 0644 "$BINARIES_DIR/bcm2712-rpi-cm5l-cm5io.dtb" \
        "$BOOTFS_DIR/bcm2712-rpi-cm5l-cm5io.dtb"
fi

# This config is inside boot.img. boot_ramdisk=1 belongs to the separate
# Web RPIBOOT bootstrap config and must NOT be placed in this file.
cat > "$BOOTFS_DIR/config.txt" <<'CONFIG'
arm_64bit=1
disable_overscan=1
enable_uart=1
uart_2ndstage=1

[all]
kernel=Image
device_tree=bcm2712-rpi-cm5-cm5io.dtb
initramfs rootfs.cpio.gz followkernel
dtoverlay=pibrick-installer
CONFIG

# The installer runs entirely from initramfs; remove persistent root-device
# arguments while preserving the remaining board-specific kernel arguments.
install -m 0644 "$CMDLINE_SOURCE" "$BOOTFS_DIR/cmdline.txt"
sed -i -E \
    -e 's/(^|[[:space:]])root=[^[:space:]]+//g' \
    -e 's/(^|[[:space:]])rootwait([[:space:]]|$)/ /g' \
    -e 's/[[:space:]]+/ /g' \
    -e 's/^ //' \
    -e 's/ $//' \
    "$BOOTFS_DIR/cmdline.txt"

# Enable the built-in 16x32 Terminus console font.
if ! grep -qw 'fbcon=font:TER16x32' "$BOOTFS_DIR/cmdline.txt"; then
    sed -i 's/$/ fbcon=font:TER16x32/' "$BOOTFS_DIR/cmdline.txt"
fi

# Size the FAT32 image from the actual payload, with 8 MiB reserved
# for FAT metadata and future firmware additions.
PAYLOAD_BYTES="$(du -sb "$BOOTFS_DIR" | awk '{print $1}')"
IMAGE_MIB=$(( (PAYLOAD_BYTES + 8 * 1024 * 1024 + 4 * 1024 * 1024 - 1) / (4 * 1024 * 1024) * 4 ))

# FAT32 minimum image size.
(( IMAGE_MIB < 32 )) && IMAGE_MIB=32

echo "[piBrick] Boot image size: ${IMAGE_MIB} MiB"

rm -f "$BOOT_IMG"
truncate -s "${IMAGE_MIB}M" "$BOOT_IMG"
"$MKFS_FAT" -F 32 -n PIBRICK "$BOOT_IMG" >/dev/null

# Copy every top-level entry recursively, retaining the overlays directory.
shopt -s dotglob nullglob
for entry in "$BOOTFS_DIR"/*; do
    "$MCOPY" -i "$BOOT_IMG" -s "$entry" ::/
done
shopt -u dotglob nullglob

# Compress boot image for Web RPIBOOT distribution.
echo "[piBrick] Compressing boot.img..."
gzip -9 -n -c "$BOOT_IMG" > "${BOOT_IMG}.gz"

echo "[piBrick] Compressed boot image:"
ls -lh "$BOOT_IMG" "${BOOT_IMG}.gz"


cat > "$BINARIES_DIR/boot-image-manifest.txt" <<MANIFEST
piBrick CM5 RAM-disk boot image
Filesystem: FAT32
Image: boot.img
Image size: ${IMAGE_MIB} MiB

Boot files:
  config.txt
  cmdline.txt
  Image
  rootfs.cpio.gz
  bcm2712-rpi-cm5-cm5io.dtb
  overlays/pibrick-installer.dtbo

The Web RPIBOOT bootstrap config is separate and should contain:
  boot_ramdisk=1
  uart_2ndstage=1
MANIFEST

echo "[piBrick] RAM-disk image ready: $BOOT_IMG"
echo "[piBrick] FAT32 image size: ${IMAGE_MIB} MiB"
echo "[piBrick] Kernel: Image ($(stat -c '%s' "$BOOTFS_DIR/Image") bytes)"
echo "[piBrick] Initramfs: rootfs.cpio.gz ($(stat -c '%s' "$BOOTFS_DIR/rootfs.cpio.gz") bytes)"
echo "[piBrick] CM5 DTB and piBrick installer overlay included."
echo "[piBrick] Boot filesystem staging directory: $BOOTFS_DIR"
