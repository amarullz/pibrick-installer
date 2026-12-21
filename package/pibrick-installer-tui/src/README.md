# piBrick OS Installer TUI

A standalone Linux terminal UI for the piBrick OS Buildroot installer. It uses ANSI terminal escape sequences, POSIX `termios`/`poll`, and Linux evdev for relative mouse input. It has **no ncurses or other TUI library dependency**.

Native development builds keep the mock Wi-Fi workflow. Buildroot/non-native builds scan for real wireless networks, connect with `wpa_supplicant`, and request an IPv4 lease with `udhcpc`. The installer also discovers GitHub releases, downloads and verifies images, flashes storage, and performs readback verification.

## Build

Run the project build script from the package root:

```sh
./scripts/build.sh --native
./scripts/build.sh --aarch64
```

Build dependencies are a C compiler and Linux system headers. There is no `-lncursesw` and no ncurses development package required.

## Controls

- Up / Down: move selection
- 1–9: select an item directly
- Enter / Space: confirm
- Esc: back
- Relative mouse vertical movement: navigate
- Left mouse button: confirm / select
- Right mouse button: back

Mouse input is read directly from a compatible `/dev/input/event*` device. Vertical relative movement is accumulated until it reaches `MOUSE_MOVE_THRESHOLD` (default 40). After any mouse action, all mouse events are ignored for `MOUSE_DEBOUNCE_MS` (default 150 ms). Horizontal movement is ignored. The application may need root permissions or suitable input-device permissions to read evdev.

## Screens

Welcome, Wi-Fi list, hidden-network SSID entry, Wi-Fi password, connecting, release selection, edition selection, target selection, confirmation, downloading, flashing, verification, and success.

The confirmation screen shows the chosen release, edition, network and target. Reboot and power-off menu actions are still placeholders.

## Notes

- The interface uses ANSI colors and an alternate screen buffer. It is intended for a Linux virtual console or a compatible terminal.
- The program restores terminal settings and cursor visibility on normal exit and handled termination signals.
- Native builds use mock network entries. Non-native builds collect the selected network credentials in memory and write a root-only temporary supplicant configuration under `/run` for the connection attempt.
- Mouse discovery selects the first relative input device that exposes `REL_Y` and `BTN_LEFT`. Hardware-specific filtering may be needed on the final piBrick image.


### Wi-Fi

On non-native builds, the installer discovers the wireless interface through
sysfs, scans nearby access points with `wpa_supplicant`/`wpa_cli`, and displays
SSID, security type, and signal strength. It supports open, WPA-Personal, and
WPA3-SAE transition/pure-SAE networks. Hidden SSIDs can be entered manually.
WPA-Enterprise and WEP networks are not supported.

The target image must provide `wpa_supplicant` with control-interface support,
`wpa_cli`, `ip`, `udhcpc`, and the correct kernel Wi-Fi driver/firmware. The
installer generates its own temporary `udhcpc` lease script at runtime, so the
BusyBox sample `default.script` does not need to be installed. The installer
runs these commands as root. Native builds continue to use the mock network
list and never connect to the host Wi-Fi.


### Selection colors

Selected menu text uses bold orange (ANSI 256-color 214) with no background fill; unselected text remains white. The password input field uses the same accent.
Menu rows keep a consistent left edge when selection changes. The password field has a minimum 20-character interior width, with the cursor shown as an underscore and remaining space padded.


### UI refinements

- Mouse movement accumulation is reset whenever a keyboard key is received, preventing
  a previous mouse gesture from triggering after keyboard navigation.
- Selected text is bold orange (ANSI 256-color 214) with no background fill.
- Removed the redundant colored top header bar; each page title is the primary heading.

### Wi-Fi runtime (non-native builds)

The Buildroot/non-native installer build uses real Wi-Fi instead of the native
mock network list. It discovers a wireless interface through sysfs, scans with
`wpa_supplicant`/`wpa_cli`, supports open and WPA-Personal networks (including
WPA3-SAE transition networks), and requests an IPv4 lease with `udhcpc`.
Hidden SSIDs can be entered manually. WPA-Enterprise and WEP networks are not
supported by this installer flow.

The target image must provide:

- `wpa_supplicant` with control-interface support
- `wpa_cli`
- `ip` (for bringing the wireless interface up)
- `udhcpc` (the installer generates its own DHCP lease script at runtime)
- A working kernel Wi-Fi driver and firmware for the device

The installer runs these commands as root. Native builds define
`PIBRICK_TUI_NATIVE` and retain the mock Wi-Fi workflow; they do not scan or
connect to the host's wireless network.
