# piBrick OS Installer TUI prototype

A standalone Linux terminal UI prototype for the piBrick OS Buildroot installer wizard. It uses ANSI terminal escape sequences, POSIX `termios`/`poll`, and Linux evdev for relative mouse input. It has **no ncurses or other TUI library dependency**.

The prototype uses placeholder network/release/storage data and simulated progress. It does not connect to Wi-Fi, call GitHub, download images, partition disks, or flash storage.

## Build

```sh
make
./pibrick-installer-tui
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
- Q: quit prototype

Mouse input is read directly from a compatible `/dev/input/event*` device. Vertical relative movement is accumulated until it reaches `MOUSE_MOVE_THRESHOLD` (default 40). After any mouse action, all mouse events are ignored for `MOUSE_DEBOUNCE_MS` (default 150 ms). Horizontal movement is ignored. The application may need root permissions or suitable input-device permissions to read evdev.

## Screens

Welcome, Wi-Fi list, Wi-Fi password, connecting, release selection, edition selection, target selection, confirmation, downloading, flashing, verification, and success/reboot.

The progress screens automatically advance using simulated progress. The confirmation screen shows the chosen release, edition, network and target.

## Notes

- The interface uses ANSI colors and an alternate screen buffer. It is intended for a Linux virtual console or a compatible terminal.
- The program restores terminal settings and cursor visibility on normal exit and handled termination signals.
- The password and network pages are visual placeholders; no real credentials are collected.
- Mouse discovery selects the first relative input device that exposes `REL_Y` and `BTN_LEFT`. Hardware-specific filtering may be needed on the final piBrick image.


### Wi-Fi password input

After selecting an SSID, the password page opens with the input field focused.
Type the password directly; characters are masked. Backspace removes the last
character, Enter continues to the connection screen, and ESC returns to the
Wi-Fi list. The prototype keeps the password in memory only and does not
connect to Wi-Fi yet.


### Selection colors

Selected menu text uses bold orange (ANSI 256-color 214) with no background fill; unselected text remains white. The password input field uses the same accent.
Menu rows keep a consistent left edge when selection changes. The password field has a minimum 20-character interior width, with the cursor shown as an underscore and remaining space padded.


### UI refinements

- Mouse movement accumulation is reset whenever a keyboard key is received, preventing
  a previous mouse gesture from triggering after keyboard navigation.
- Selected text is bold orange (ANSI 256-color 214) with no background fill.
- Removed the redundant colored top header bar; each page title is the primary heading.
