#!/usr/bin/env bash
set -Eeuo pipefail

# Sparse loop-backed eMMC/NVMe devices for native piBrick Installer testing.
# The /dev aliases are symlinks to loop devices, not real mmcblk/nvme devices.

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
DEVICE_DIR="${PIBRICK_SIM_DIR:-$PROJECT_ROOT/build/devices}"
STATE_FILE="$DEVICE_DIR/state"
EMMC_SIZE="${PIBRICK_SIM_EMMC_SIZE:-8G}"
NVME_SIZE="${PIBRICK_SIM_NVME_SIZE:-16G}"
EMMC_ALIAS=/dev/mmcblk0
NVME_ALIAS=/dev/nvme0n1

usage() {
    cat <<USAGE
Usage: sudo $0 <command> [device]

Commands:
  start [emmc|nvme|both]  Activate one or both simulated devices (default: both).
  stop  [emmc|nvme|both]  Deactivate one or both devices (default: both).
  status                  Show active devices.

Examples:
  sudo $0 start emmc
  sudo $0 start nvme
  sudo $0 start both
  sudo $0 stop emmc
  sudo $0 stop both
  sudo $0 status

Environment overrides:
  PIBRICK_SIM_DIR          Image/state directory (default: $PROJECT_ROOT/build/devices)
  PIBRICK_SIM_EMMC_SIZE    eMMC image size (default: 8G)
  PIBRICK_SIM_NVME_SIZE    NVMe image size (default: 16G)

Images are retained after stop. Remove build/devices/*.img to reset them.
Aliases are symlinks; this does not emulate real /sys/block device identities.
USAGE
}

require_root() {
    if (( EUID != 0 )); then
        echo "Please run with sudo: sudo $0 $*" >&2
        exit 1
    fi
}

require_commands() {
    local missing=() cmd
    for cmd in losetup sfdisk udevadm lsblk truncate mkfs.vfat mkfs.ext4; do
        command -v "$cmd" >/dev/null 2>&1 || missing+=("$cmd")
    done
    if ((${#missing[@]})); then
        printf 'Missing required commands: %s\n' "${missing[*]}" >&2
        echo "On Ubuntu: sudo apt install util-linux dosfstools e2fsprogs" >&2
        exit 1
    fi
}

normalize_selection() {
    case "${1:-both}" in
        emmc) printf 'emmc\n' ;;
        nvme) printf 'nvme\n' ;;
        both) printf 'emmc\nnvme\n' ;;
        *) echo "Invalid device '$1'. Choose emmc, nvme, or both." >&2; exit 2 ;;
    esac
}

load_state() {
    loop_emmc=''
    loop_nvme=''
    if [[ -f "$STATE_FILE" ]]; then
        while IFS='=' read -r key value; do
            case "$key" in
                loop_emmc) loop_emmc="$value" ;;
                loop_nvme) loop_nvme="$value" ;;
            esac
        done < "$STATE_FILE"
    fi
}

save_state() {
    mkdir -p "$DEVICE_DIR"
    : > "$STATE_FILE"
    [[ -n "$loop_emmc" ]] && printf 'loop_emmc=%s\n' "$loop_emmc" >> "$STATE_FILE"
    [[ -n "$loop_nvme" ]] && printf 'loop_nvme=%s\n' "$loop_nvme" >> "$STATE_FILE"
    [[ -s "$STATE_FILE" ]] || rm -f "$STATE_FILE"
}

check_aliases_free() {
    local alias_path
    for alias_path in "$@"; do
        if [[ -e "$alias_path" || -L "$alias_path" ]]; then
            echo "Refusing to overwrite existing path: $alias_path" >&2
            echo "Check it manually before starting the simulator." >&2
            return 1
        fi
    done
}

create_disk_image() {
    local image="$1" size="$2" label="$3"
    if [[ -e "$image" ]]; then
        echo "Reusing existing $label image: $image"
        return 1 # Existing image; don't format it again.
    fi

    echo "Creating sparse $label image: $image ($size)"
    mkdir -p "$DEVICE_DIR"
    truncate -s "$size" "$image"
    printf 'label: gpt\n,512M,U\n,,L\n' | sfdisk "$image" >/dev/null
    return 0 # New image; caller must format its partitions.
}

attach_disk() {
    local image="$1" alias_path="$2" loopdev
    loopdev="$(losetup --find --show --partscan "$image")"
    udevadm settle >/dev/null 2>&1 || true
    for _ in {1..50}; do
        [[ -b "${loopdev}p1" && -b "${loopdev}p2" ]] && break
        sleep 0.1
    done
    if [[ ! -b "${loopdev}p1" || ! -b "${loopdev}p2" ]]; then
        echo "Partition devices did not appear for $loopdev" >&2
        losetup -d "$loopdev" || true
        return 1
    fi
    ln -s "$loopdev" "$alias_path"
    ln -s "${loopdev}p1" "${alias_path}p1"
    ln -s "${loopdev}p2" "${alias_path}p2"
    printf '%s\n' "$loopdev"
}

start_one() {
    local device="$1" image alias_path size label loopdev newly_created
    case "$device" in
        emmc)
            image="$DEVICE_DIR/emmc.img"; alias_path="$EMMC_ALIAS"; size="$EMMC_SIZE"; label=eMMC
            [[ -z "$loop_emmc" ]] || { echo "eMMC is already active on $loop_emmc"; return 0; }
            ;;
        nvme)
            image="$DEVICE_DIR/nvme.img"; alias_path="$NVME_ALIAS"; size="$NVME_SIZE"; label=NVMe
            [[ -z "$loop_nvme" ]] || { echo "NVMe is already active on $loop_nvme"; return 0; }
            ;;
    esac

    check_aliases_free "$alias_path" "${alias_path}p1" "${alias_path}p2"
    if create_disk_image "$image" "$size" "$label"; then newly_created=1; else newly_created=0; fi
    loopdev="$(attach_disk "$image" "$alias_path")"

    if (( newly_created )); then
        echo "Formatting simulated $label partitions..."
        mkfs.vfat -F 32 -n PIBRICK_EFI "${alias_path}p1" >/dev/null
        if [[ "$device" == emmc ]]; then
            mkfs.ext4 -F -L PIBRICK_EMMC "${alias_path}p2" >/dev/null
        else
            mkfs.ext4 -F -L PIBRICK_NVME "${alias_path}p2" >/dev/null
        fi
    fi

    if [[ "$device" == emmc ]]; then loop_emmc="$loopdev"; else loop_nvme="$loopdev"; fi
    save_state
    echo "$label active: $alias_path -> $loopdev"
}

stop_one() {
    local device="$1" loopdev='' alias_path=''
    case "$device" in
        emmc) loopdev="$loop_emmc"; alias_path="$EMMC_ALIAS" ;;
        nvme) loopdev="$loop_nvme"; alias_path="$NVME_ALIAS" ;;
    esac
    if [[ -z "$loopdev" ]]; then
        echo "$device is not active."
        return 0
    fi
    rm -f "$alias_path" "${alias_path}p1" "${alias_path}p2"
    losetup -d "$loopdev"
    if [[ "$device" == emmc ]]; then loop_emmc=''; else loop_nvme=''; fi
    save_state
    echo "$device stopped; image retained."
}

start_simulator() {
    require_root start
    require_commands
    mkdir -p "$DEVICE_DIR"
    load_state
    local device
    while IFS= read -r device; do start_one "$device"; done < <(normalize_selection "${1:-both}")
    udevadm settle >/dev/null 2>&1 || true
    show_status
}

stop_simulator() {
    require_root stop
    load_state
    local selection=() device
    mapfile -t selection < <(normalize_selection "${1:-both}")
    # Reverse order is convenient when stopping both; devices are independent.
    for ((i=${#selection[@]}-1; i>=0; i--)); do
        device="${selection[i]}"
        stop_one "$device"
    done
    udevadm settle >/dev/null 2>&1 || true
    [[ -n "$loop_emmc$loop_nvme" ]] || echo "Simulator stopped. Image files remain in $DEVICE_DIR."
}

show_status() {
    load_state
    if [[ -z "$loop_emmc$loop_nvme" ]]; then
        echo "Simulator is not active."
        return 0
    fi
    echo "Active simulated devices:"
    local loops=()
    if [[ -n "$loop_emmc" ]]; then
        printf 'eMMC: %s -> %s\n' "$EMMC_ALIAS" "$loop_emmc"
        loops+=("$loop_emmc")
    fi
    if [[ -n "$loop_nvme" ]]; then
        printf 'NVMe: %s -> %s\n' "$NVME_ALIAS" "$loop_nvme"
        loops+=("$loop_nvme")
    fi
    lsblk -o NAME,PATH,SIZE,TYPE,FSTYPE,LABEL "${loops[@]}"
}

case "${1:-}" in
    start)  start_simulator "${2:-both}" ;;
    stop)   stop_simulator "${2:-both}" ;;
    status) show_status ;;
    -h|--help|help) usage ;;
    *) usage >&2; exit 2 ;;
esac
