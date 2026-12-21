# piBrick Installer TUI

Standalone Linux terminal application used by the piBrick OS installer. The
application is also packaged as a Buildroot package, but its development and
standalone builds do not require a Buildroot tree.

## Project layout

- `src/`: application source and the shared Makefile.
- `scripts/build.sh`: native or AArch64 standalone build.
- `scripts/deploy.sh`: copy an AArch64 build to a running device over SSH.
- `Config.in`, `pibrick-installer-tui.mk`: Buildroot package integration.
- `output/`: generated binaries; intentionally excluded from Git.

## Host dependencies

On Ubuntu or WSL2 Ubuntu, for native and AArch64 builds:

```sh
sudo apt update
sudo apt install build-essential gcc-aarch64-linux-gnu binutils-aarch64-linux-gnu
```

The TUI has no ncurses dependency. It uses libc/POSIX APIs and Linux input-event
headers available from the standard Linux development environment.

## Standalone build

Build for the current machine:

```sh
./scripts/build.sh
./output/native/pibrick-installer-tui
```

Cross-compile for 64-bit ARM Linux:

```sh
./scripts/build.sh --aarch64
file output/aarch64/pibrick-installer-tui
```

Use a custom compiler:

```sh
./scripts/build.sh --aarch64 --cc /path/to/aarch64-linux-gnu-gcc
```

Clean the selected output binary before building:

```sh
./scripts/build.sh --aarch64 --clean
```

The AArch64 binary is dynamically linked by default. Ensure its target libc ABI
matches the piBrick OS image. If exact Buildroot ABI compatibility is required,
build through the Buildroot package or pass the matching Buildroot toolchain
compiler with `--cc`.

## Deploy to a running piBrick OS

After cross-compiling:

```sh
./scripts/deploy.sh root@192.168.1.50
```

The default destination is `/usr/local/bin/pibrick-installer-tui`. You can
provide another destination as the second argument. The script uses SSH and
SCP; the remote account must have permission to write to the destination.

Run it on the device:

```sh
/usr/local/bin/pibrick-installer-tui
```

## Buildroot integration

Keep this directory in the external Buildroot tree at:

```text
package/pibrick-installer-tui/
├── Config.in
├── pibrick-installer-tui.mk
└── src/
    ├── Makefile
    └── installer_tui.c
```

The Buildroot package invokes the same `src/Makefile` used by standalone
builds, supplying Buildroot's target compiler and flags. No standalone scripts
or generated output are needed by Buildroot.

## Current application status

The current UI is a prototype. Wi-Fi discovery/connection, release retrieval,
image download, storage selection, flashing and verification are still
simulated or placeholder behavior. See `src/README.md` for current controls and
prototype details.
