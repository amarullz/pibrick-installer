# piBrick Installer OS (Buildroot)

Minimal Buildroot-based installer environment for Raspberry Pi CM5.

The image includes:
- piBrick AMOLED panel driver (`panel-pibrick`)
- piBrick Installer TUI (`pibrick-installer-tui`)
- Automatic panel module loading at boot
- Automatic TUI launch on the first virtual console (tty1)
- Compressed CPIO initramfs for RAM-based boot
- FAT32 boot image for Web RPIBoot distribution

The TUI is currently a prototype. Its Wi-Fi, release selection, download, flash, and verification screens use placeholder data and simulated progress; they do not yet perform real networking or storage installation.

## Workspace layout

```text
pibrick-installer/
├── init.sh
├── build.sh
├── .gitignore
├── README.md
├── Config.in
├── external.desc
├── external.mk
├── configs/
│   └── pibrick_cm5_defconfig
├── board/
│   └── pibrick/
│       └── cm5/
│           ├── pibrick-installer.dts
│           ├── pibrick-upstream.dts
│           ├── linux.fragment
│           ├── pibrick-post-build.sh
│           └── pibrick-post-image.sh
└── package/
    ├── pibrick-panel/
    │   ├── Config.in
    │   ├── pibrick-panel.mk
    │   └── src/
    │       ├── Makefile
    │       └── panel-pibrick.c
    └── pibrick-installer-tui/
        ├── Config.in
        ├── pibrick-installer-tui.mk
        └── src/
            ├── installer_tui.c
            ├── Makefile
            └── README.md
```

## Workspace directories

The project integration files are tracked in this repository. Buildroot source, downloaded packages, and generated build output are excluded from version control.

These directories are automatically created by `init.sh` when missing:

| Directory | Purpose |
|---|---|
| `work/` | Buildroot source tree |
| `dl/` | Buildroot and package download cache |
| `output/` | Build output and generated boot images |

Expected runtime structure:

```text
pibrick-installer/
├── work/
│   └── buildroot-2026.11/
├── dl/
│   └── buildroot/
│       ├── buildroot-2026.11.tar.gz
│       └── ... package downloads
└── output/
    └── buildroot/
        ├── build/
        ├── host/
        ├── target/
        └── images/
```

## Requirements

Host system:
- Linux environment (Ubuntu or compatible distribution; WSL2 is supported)
- Bash
- `curl` or `wget` for downloading Buildroot
- `tar` for extracting Buildroot
- Standard Buildroot host build dependencies

Buildroot version: **2026.11**

## Prepare Environment

Before building piBrick Installer, install the required host packages on Ubuntu or WSL2 Ubuntu.

Buildroot requires a Linux development environment with standard compilation tools, archive utilities, source download tools, and configuration dependencies. The piBrick CM5 kernel build also requires additional kernel development utilities.

### Install system packages

Run:

```bash

sudo apt update

sudo apt install -y \
    bash \
    bc \
    binutils \
    build-essential \
    bison \
    bzip2 \
    ca-certificates \
    cpio \
    curl \
    device-tree-compiler \
    diffutils \
    dosfstools \
    file \
    findutils \
    flex \
    g++ \
    gawk \
    gcc \
    git \
    gzip \
    libelf-dev \
    libncurses-dev \
    libssl-dev \
    make \
    mtools \
    patch \
    perl \
    python3 \
    rsync \
    sed \
    tar \
    unzip \
    wget \
    which \
    xz-utils
```

These packages cover the mandatory Buildroot host requirements and the additional dependencies used by this project. See the [Buildroot System Requirements](https://buildroot.org/downloads/manual/manual.html#requirement) for the upstream dependency list.

### Build environment notes

- Run Buildroot as a normal user. Use `sudo` only when installing system packages.
- WSL2 Ubuntu is supported.
- Make sure the project directory is located in the Linux filesystem rather than `/mnt/c/` or another Windows-mounted filesystem. This avoids filesystem permission and performance issues.
- Ensure sufficient free disk space for Buildroot source downloads, compilation, and generated images.
- The project uses Buildroot's own host tools for device-tree compilation and FAT32 image generation. These are built or installed into `output/buildroot/host/` and do not need to be installed separately through APT.

## Buildroot bootstrap

`init.sh` automatically prepares the Buildroot workspace.

When Buildroot is not available at `work/buildroot-2026.11/`, it:

1. Creates the required `work/`, `dl/`, and `output/` directories.
2. Checks the Buildroot download cache.
3. Downloads the official Buildroot 2026.11 archive if it is not cached.
4. Validates the downloaded archive.
5. Extracts Buildroot into `work/buildroot-2026.11/`.
6. Validates the extracted source tree.
7. Exports the project environment variables and validates the piBrick project files.

The downloaded archive is cached at:

```text
dl/buildroot/buildroot-2026.11.tar.gz
```

Subsequent initializations reuse the cached archive or existing extracted source tree. Buildroot is not downloaded again when the source tree is already available.

An existing but incomplete Buildroot source directory is reported as an error rather than automatically overwritten.

## Build

Run from the repository root using Bash:

```bash
./build.sh --reconfigure
```

The build script initializes the environment automatically, so there is no need to source `init.sh` separately.

For subsequent incremental builds:

```bash
./build.sh
```

Other options:

```bash
./build.sh --menuconfig
./build.sh --clean
./build.sh --help
```

Use `--reconfigure` for the first build or after changing the project defconfig. Normal builds reuse the existing Buildroot configuration.

You can also initialize the environment manually:

```bash
source ./init.sh
```

## Boot behavior

The Buildroot post-build hook configures the existing BusyBox init `tty1` entry to run `/usr/bin/pibrick-installer-tui` as a respawn process.

It also creates:

```text
/etc/modules-load.d/pibrick-panel.conf
```

This file is consumed by Buildroot's existing `S11modules` service to load `panel-pibrick`.

The installer uses an external compressed CPIO initramfs and runs entirely in RAM. It does not require a persistent root filesystem.

## Web RPIBoot boot image

The post-image hook prepares a standalone FAT32 boot image for distribution through piBrick Web RPIBoot.

The generated boot image contains the Raspberry Pi firmware files together with the Buildroot kernel, initramfs, CM5 device tree, and piBrick display overlay.

### Boot image preparation

The post-image hook performs the following operations:

1. Compiles `pibrick-installer.dts` into `pibrick-installer.dtbo` using the Buildroot host device-tree compiler.
2. Copies the Raspberry Pi firmware files into the `pibrick-bootfs/` staging directory.
3. Adds the Buildroot kernel (`Image`), compressed CPIO initramfs (`rootfs.cpio.gz`), and CM5 device tree.
4. Includes the CM5L device tree when available.
5. Generates a dedicated `config.txt` for the piBrick installer.
6. Copies the original firmware `cmdline.txt`, removes persistent root-device arguments, and enables the Terminus 16x32 console font.
7. Calculates the required FAT32 image size from the actual staged payload.
8. Creates and formats `boot.img` as a FAT32 filesystem.
9. Copies the staged boot files recursively into the FAT32 image.
10. Compresses the resulting image into `boot.img.gz`.

### Boot configuration

The `config.txt` inside `boot.img` is generated as:

```ini
arm_64bit=1
disable_overscan=1
enable_uart=1
uart_2ndstage=1

[all]
kernel=Image
device_tree=bcm2712-rpi-cm5-cm5io.dtb
initramfs rootfs.cpio.gz followkernel
dtoverlay=pibrick-installer
```

The kernel command line is based on the original Raspberry Pi firmware `cmdline.txt`.

The post-image hook removes:
- `root=...`
- `rootwait`

It preserves the remaining board-specific kernel arguments and adds:

```text
fbcon=font:TER16x32
```

This enables the built-in Terminus 16x32 console font for the installer interface.

### FAT32 image sizing

The boot image is sized dynamically based on the actual contents of `pibrick-bootfs/`.

The calculation reserves additional space for FAT metadata and future firmware additions, rounds the result to a 4 MiB boundary, and enforces a minimum image size of 32 MiB.

The resulting image is formatted as FAT32 with the volume label:

```text
PIBRICK
```

### Web RPIBoot integration

The generated `boot.img.gz` is intended to be supplied to the Web RPIBoot workflow as the compressed boot filesystem image.

The Web RPIBoot bootstrap configuration is separate from the `config.txt` inside `boot.img`.

It should contain:

```ini
boot_ramdisk=1
uart_2ndstage=1
```

**Important:** `boot_ramdisk=1` belongs to the Web RPIBoot bootstrap configuration. It must not be added to the `config.txt` inside `boot.img`.

### Generated boot image files

After a successful build, the main output directory contains:

```text
output/buildroot/images/
├── rootfs.cpio
├── rootfs.cpio.gz
├── boot.img
├── boot.img.gz
├── boot-image-manifest.txt
└── pibrick-bootfs/
    ├── config.txt
    ├── cmdline.txt
    ├── Image
    ├── rootfs.cpio.gz
    ├── bcm2712-rpi-cm5-cm5io.dtb
    ├── bcm2712-rpi-cm5l-cm5io.dtb  (if available)
    ├── overlays/
    │   └── pibrick-installer.dtbo
    └── ... Raspberry Pi firmware files
```

| Output | Description |
|---|---|
| `rootfs.cpio` | Uncompressed Buildroot initramfs |
| `rootfs.cpio.gz` | Compressed Buildroot initramfs |
| `pibrick-bootfs/` | Staging directory containing all FAT32 boot filesystem files |
| `boot.img` | Complete FAT32 boot image |
| `boot.img.gz` | Compressed FAT32 boot image for distribution |
| `boot-image-manifest.txt` | Boot image information and Web RPIBoot configuration notes |

The primary deliverable for Web RPIBoot is:

```text
output/buildroot/images/boot.img.gz
```

The uncompressed `boot.img` is also retained for inspection and direct testing.

## Environment initializer

`init.sh` is responsible for preparing and validating the development environment.

It:
- Removes PATH entries containing whitespace that could interfere with Buildroot.
- Creates the required `work/`, `dl/`, and `output/` directories.
- Downloads Buildroot 2026.11 when the source tree is missing.
- Reuses a valid cached Buildroot archive when available.
- Extracts and validates the Buildroot source tree.
- Exports project, Buildroot, download-cache, and output paths.
- Validates the required project integration files and executable hooks.

It does not modify tracked project source files or automatically overwrite an existing Buildroot source tree.

## Generated output

The main deliverable after a successful build is:

```text
output/buildroot/images/boot.img.gz
```

This compressed FAT32 boot image contains everything required to boot the piBrick Installer from RAM through the Web RPIBoot workflow.

No `sdcard.img`, `boot.vfat`, or persistent ext4 root filesystem is generated by this configuration.