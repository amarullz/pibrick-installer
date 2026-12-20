# piBrick Installer OS (Buildroot)

Minimal Buildroot-based installer environment for Raspberry Pi CM5.

The image includes:
- piBrick AMOLED panel driver (`panel-pibrick`)
- piBrick Installer TUI (`pibrick-installer-tui`)
- Automatic panel module loading at boot
- Automatic TUI launch on the first virtual console (tty1)
- Compressed CPIO initramfs for RAM-based boot through Web RPIBoot

The TUI is currently a prototype. Its Wi-Fi, release selection, download,
flash, and verification screens use placeholder data and simulated progress;
they do not yet perform real networking or storage installation.

## Workspace layout

```text
pibrick-installer/
├── init.sh
├── build.sh
├── Config.in
├── external.desc
├── external.mk
├── configs/pibrick_cm5_defconfig
├── board/pibrick/cm5/
│   ├── pibrick-installer.dts
│   ├── pibrick-upstream.dts
│   ├── pibrick-post-build.sh
│   └── pibrick-post-image.sh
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

## External build dependencies

The project integration files above are tracked in this repository. Buildroot's
upstream source, its download cache, and generated build output remain outside
version control:

- `work/buildroot-2026.11/` — extracted Buildroot 2026.11 source tree
- `dl/buildroot/` — Buildroot package download cache
- `output/buildroot/` — Buildroot output and generated images (created by Buildroot make)

Place the Buildroot 2026.11 source tree at `work/buildroot-2026.11/` before
building. The Buildroot make process creates its download-cache and output
directories as needed. `init.sh` does not create directories, download or extract
Buildroot, clone repositories, or generate project files.

## Build

Run from the repository root using Bash:

```bash
source ./init.sh
./build.sh --reconfigure
```

Use `--reconfigure` for the first build or after changing the project defconfig.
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

## Boot behavior

The Buildroot post-build hook configures the existing BusyBox init `tty1`
entry to run `/usr/bin/pibrick-installer-tui` as a respawn process. It also
creates `/etc/modules-load.d/pibrick-panel.conf`, which is consumed by
Buildroot's existing `S11modules` service to load `panel-pibrick`.

The post-image hook compiles the CM5 overlay, places the compressed CPIO
initramfs beside the Raspberry Pi firmware boot files, and assembles a
standalone `images/web-rpiboot/` payload. It configures `config.txt` to
load the initramfs externally:

```ini
kernel=Image
initramfs rootfs.cpio.gz followkernel
dtoverlay=pibrick-installer
```

Buildroot produces both `rootfs.cpio.gz` and the existing ext4 root filesystem.
The ext4 filesystem is retained for compatibility with the current full
`sdcard.img` workflow; the boot configuration selects the CPIO initramfs, so
the installer itself runs from RAM.

The post-image hook also creates `images/web-rpiboot/`, a ready-to-serve copy
of the Raspberry Pi firmware boot files containing the kernel, CM5 DTBs,
piBrick overlay, configuration, and initramfs. It generates the upstream
Raspberry Pi genimage file list with a 128 MiB FAT boot partition so the kernel
and initramfs fit, then delegates SD-card image generation to Buildroot's
original CM5 image script.

## Environment initializer

`init.sh` only:
- Cleans invalid whitespace-containing PATH entries for Buildroot.
- Exports project, Buildroot, download-cache, and output paths.
- Validates that all required source/integration files and dependency
  directories already exist.

It does not create directories or files, copy, edit, download, clone, extract, or delete files.
