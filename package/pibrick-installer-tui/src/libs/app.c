/* piBrick Installer application state and workflow.
 * Included by installer_tui.c; do not compile this file separately.
 */

#define MAX_ITEMS 13
#define WIFI_SSID_MAX 32
#ifndef PIBRICK_TUI_NATIVE
typedef enum {
    WIFI_SECURITY_OPEN,
    WIFI_SECURITY_PSK,
    WIFI_SECURITY_SAE,
    WIFI_SECURITY_SAE_ONLY,
    WIFI_SECURITY_UNSUPPORTED
} WifiSecurity;
static WifiSecurity wifi_selected_security = WIFI_SECURITY_PSK;
#endif
#ifndef PIBRICK_TUI_DISABLE_MOUSE
#define MOUSE_MOVE_THRESHOLD 40
#define MOUSE_DEBOUNCE_MS 150
#endif
#define ESC_TIMEOUT_MS 35

/* Native development uses stable /dev aliases created by scripts/devices.sh.
 * Those aliases resolve to the dynamically allocated loop devices. */
#ifdef PIBRICK_TUI_NATIVE
#define PIBRICK_EMMC_DEVICE_PATH "/dev/mmcblk0"
#define PIBRICK_NVME_DEVICE_PATH "/dev/nvme0n1"
#else
#define PIBRICK_EMMC_DEVICE_PATH "/dev/mmcblk0"
#define PIBRICK_NVME_DEVICE_PATH "/dev/nvme0n1"
#endif

typedef enum {
    PAGE_WELCOME, PAGE_WIFI, PAGE_SSID, PAGE_PASSWORD, PAGE_CONNECTING,
    PAGE_RELEASE, PAGE_EDITION, PAGE_TARGET, PAGE_CONFIRM,
    PAGE_DOWNLOAD, PAGE_FLASH, PAGE_VERIFY, PAGE_SUCCESS,
    PAGE_TERMINAL_PROMPT, PAGE_SSH_PROMPT, PAGE_BOOT_SELECT,
    PAGE_SYSTEM_ACTION, PAGE_COUNT
} Page;

typedef struct {
    const char *title;
    const char *subtitle;
    const char *items[MAX_ITEMS];
    int count;
    int selected;
} Menu;

typedef struct {
    char image_filename[256];
    char image_url[1024];
    char checksum_filename[272];
    char checksum_url[1024];
    char sha256[65];
    unsigned long long image_size_bytes;
    char image_size_label[16];
    int available;
} ReleaseEdition;

static struct termios original_termios;
static int terminal_configured;
static int running = 1;
static int open_terminal_requested;
/* Set when the user chose to connect Wi-Fi before opening the shell. */
static int terminal_after_wifi;
#ifndef PIBRICK_TUI_DISABLE_MOUSE
static int mouse_fd = -1;
static int mouse_delta_y;
static long long mouse_ignore_until;
#endif
static Page page = PAGE_WELCOME;
static int progress_value;
static int system_action_poweroff;
static Page system_action_return_page = PAGE_WELCOME;
static uint32_t pending_boot_order;
static int welcome_has_nvme;
static char boot_order_error[160];
static long long system_action_started_ms;
static int system_action_seconds_left;
static unsigned long long progress_current_bytes;
static unsigned long long progress_total_bytes;
static unsigned long long progress_target_bytes;
static double progress_speed_bytes_sec;
/* Suppress menu rendering while synchronous online operations are running. */
static int ui_loading;
static int help_open;
static const char *ui_loading_message = "Please wait...";
static int demo_tick;
static const char *wifi_name = "piBrick-Home";
static const char *release_name = "";
static char release_versions[MAX_ITEMS][64];
static char release_tags[MAX_ITEMS][128];
static char release_labels[MAX_ITEMS][128];
static int release_count;
static ReleaseEdition release_editions[2];
static char edition_menu_labels[2][64];
static int selected_edition_index;
static int download_attempted;
static int download_failed;
static int flash_attempted;
static int flash_failed;
static int verify_attempted;
static int verify_failed;
static char flash_error[192];
static char download_directory[512];
static char downloaded_image_path[1024];
static char download_error[160];
static const char *edition_name = "GNOME";
static const char *target_name = "eMMC / SD Card";
static const char *target_device_path = PIBRICK_EMMC_DEVICE_PATH;
static const char *target_device_paths[2];
static const char *target_device_names[2];
static int target_device_count;
#define WIFI_PASSWORD_MAX 63
static char wifi_password[WIFI_PASSWORD_MAX + 1];
static size_t wifi_password_len;
static char wifi_ssid_input[WIFI_SSID_MAX + 1];
static size_t wifi_ssid_len;
static int wifi_manual_entry;
static int wifi_connection_attempted;

#ifndef PIBRICK_TUI_NATIVE
static int wifi_is_connected(void);
static int wifi_scan_networks(void);
static int wifi_select_network(int index);
static void wifi_select_manual(const char *ssid);
static int wifi_connect_network(void);
static const char *wifi_last_error(void);
static void wifi_restore_selected_password(void);
#endif

static Menu menus[PAGE_COUNT] = {
    [PAGE_WELCOME] = {"Welcome to piBrick OS", "A simple installer for your piBrick device", {"Start installation", "------", "Open Terminal", "------", "Reboot Into", "Reboot", "Power off"}, 7, 0},
    [PAGE_WIFI] = {"Connect to Wi-Fi", "Select a wireless network", {"piBrick-Home       WPA2   [||||]", "Workshop           WPA2   [||| ]", "Mobile Hotspot     WPA2   [||  ]", "------", "Other network...", "Rescan networks"}, 6, 0},
    [PAGE_SSID] = {"Hidden Wi-Fi network", "Enter the network name (SSID)", {NULL}, 0, 0},
    [PAGE_PASSWORD] = {"Wi-Fi password", "Enter the password for the selected network", {NULL}, 0, 0},
    [PAGE_CONNECTING] = {"Connecting to Wi-Fi", "Please wait while the installer connects", {"Connecting to piBrick-Home..."}, 1, 0},
    [PAGE_RELEASE] = {"Select piBrick OS release", "Loading available releases from GitHub...", {"Loading releases..."}, 1, 0},
    [PAGE_EDITION] = {"Select edition", "Choose which piBrick OS image to install", {"GNOME", "Minimal"}, 2, 0},
    [PAGE_TARGET] = {"Select installation target", "Choose the storage device to erase and install", {"eMMC / SD Card    32 GB - Internal", "NVMe              256 GB - PCIe"}, 2, 0},
    [PAGE_CONFIRM] = {"Ready to install", "Review your selections before continuing", {"Start installation", "Go back"}, 2, 0},
    [PAGE_DOWNLOAD] = {"Downloading piBrick OS", "Press C to stop the download", {"C  Stop download"}, 1, 0},
    [PAGE_FLASH] = {"Installing piBrick OS", "Writing image to selected storage", {"Do not power off your device"}, 1, 0},
    [PAGE_VERIFY] = {"Verifying installation", "Checking the written image", {"Please wait..."}, 1, 0},
    [PAGE_SUCCESS] = {"Installation complete!", "piBrick OS has been installed successfully", {"Reboot into installed OS", "Reboot device", "Power off"}, 3, 0},
    [PAGE_BOOT_SELECT] = {"Reboot Into", "Choose which storage device to boot first", {"NVMe", "eMMC"}, 2, 0},
    [PAGE_TERMINAL_PROMPT] = {"Open Terminal", "Would you like to connect to Wi-Fi first?", {"Connect to Wi-Fi, then open terminal", "Open terminal without Wi-Fi", "Cancel"}, 3, 0},
    [PAGE_SSH_PROMPT] = {"Enable SSH server?", "Allow remote terminal access over Wi-Fi?", {"Yes, enable SSH server", "No, continue without SSH"}, 2, 0}
};

/* Implemented in libs/release.c and libs/ui.c. */
static int load_releases(void);
static int load_release_assets(int release_index);
static void draw_screen(void);

static void open_wifi_page(void) {
    page = PAGE_WIFI;
#ifdef PIBRICK_TUI_NATIVE
    menus[PAGE_WIFI].subtitle = "Select a wireless network";
    draw_screen();
#else
    menus[PAGE_WIFI].subtitle = "Scanning for wireless networks...";
    ui_loading_message = "Scanning for nearby Wi-Fi networks...";
    ui_loading = 1;
    draw_screen();
    int result = wifi_scan_networks();
    ui_loading = 0;
    if (result < 0) menus[PAGE_WIFI].subtitle = wifi_last_error();
    draw_screen();
#endif
}

static void open_release_page(void) {
    page = PAGE_RELEASE;
    menus[PAGE_RELEASE].subtitle = "Fetching available releases from GitHub...";
    menus[PAGE_RELEASE].items[0] = "Loading releases...";
    menus[PAGE_RELEASE].count = 1;
    menus[PAGE_RELEASE].selected = 0;
    release_count = 0;
    ui_loading_message = "Fetching available releases from GitHub...";
    ui_loading = 1;
    draw_screen();

    release_count = load_releases();
    ui_loading = 0;
    if (release_count > 0) {
        menus[PAGE_RELEASE].subtitle = "Choose a release to install - latest is listed first";
    } else {
        menus[PAGE_RELEASE].subtitle = "Unable to load releases. Press Enter to retry, Esc to go back.";
        menus[PAGE_RELEASE].items[0] = "Retry loading releases";
        menus[PAGE_RELEASE].count = 1;
        menus[PAGE_RELEASE].selected = 0;
    }
    draw_screen();
}

/* Device availability is determined from the live block-device node.
 * stat() follows the simulator's /dev symlinks, so a loop-backed device is
 * accepted only while its backing loop device is attached. */
static int installer_device_exists(const char *path) {
    struct stat st;
    return path && stat(path, &st) == 0 && S_ISBLK(st.st_mode);
}

/* Refresh only the availability-dependent item; all existing menu labels,
 * separators, and their order remain unchanged. */
static void refresh_welcome_menu(void) {
    welcome_has_nvme = installer_device_exists(PIBRICK_NVME_DEVICE_PATH);
    if (welcome_has_nvme) {
        menus[PAGE_WELCOME].items[4] = "Reboot Into";
        menus[PAGE_WELCOME].items[5] = "Reboot";
        menus[PAGE_WELCOME].items[6] = "Power off";
        menus[PAGE_WELCOME].count = 7;
    } else {
        menus[PAGE_WELCOME].items[4] = "Reboot";
        menus[PAGE_WELCOME].items[5] = "Power off";
        menus[PAGE_WELCOME].items[6] = NULL;
        menus[PAGE_WELCOME].count = 6;
    }
    if (menus[PAGE_WELCOME].selected >= menus[PAGE_WELCOME].count)
        menus[PAGE_WELCOME].selected = menus[PAGE_WELCOME].count - 1;
}

/* Raspberry Pi property mailbox: set EEPROM boot order using /dev/vcio.
 * This is the equivalent of:
 *   vcmailbox 0x0003808b 4 4 <boot-order>
 */
#ifndef IOCTL_MBOX_PROPERTY
#define IOCTL_MBOX_PROPERTY _IOWR(100, 0, char *)
#endif

static int set_boot_order(uint32_t boot_order) {
    int fd;
    uint32_t message[7] = {
        (uint32_t)sizeof(message),
        0,
        0x0003808b,
        4,
        4,
        boot_order,
        0
    };

    fd = open("/dev/vcio", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        snprintf(boot_order_error, sizeof(boot_order_error),
                 "Cannot open /dev/vcio: %.120s", strerror(errno));
        return -1;
    }

    if (ioctl(fd, IOCTL_MBOX_PROPERTY, message) < 0) {
        snprintf(boot_order_error, sizeof(boot_order_error),
                 "Mailbox request failed: %.120s", strerror(errno));
        close(fd);
        return -1;
    }
    close(fd);

    if (message[1] != 0x80000000 || message[4] != 0x80000004) {
        snprintf(boot_order_error, sizeof(boot_order_error),
                 "Mailbox rejected the boot-order request");
        return -1;
    }

    boot_order_error[0] = '\0';
    return 0;
}

static void open_target_page(void) {
    target_device_count = 0;
    menus[PAGE_TARGET].count = 0;
    menus[PAGE_TARGET].selected = 0;

    if (installer_device_exists(PIBRICK_EMMC_DEVICE_PATH)) {
        target_device_paths[target_device_count] = PIBRICK_EMMC_DEVICE_PATH;
        target_device_names[target_device_count] = "eMMC / SD Card";
        menus[PAGE_TARGET].items[target_device_count] = "eMMC / SD Card";
        ++target_device_count;
    }

    if (installer_device_exists(PIBRICK_NVME_DEVICE_PATH)) {
        target_device_paths[target_device_count] = PIBRICK_NVME_DEVICE_PATH;
        target_device_names[target_device_count] = "NVMe";
        menus[PAGE_TARGET].items[target_device_count] = "NVMe";
        ++target_device_count;
    }

    if (target_device_count == 0) {
        menus[PAGE_TARGET].items[0] = "No supported storage devices detected";
        menus[PAGE_TARGET].count = 1;
        menus[PAGE_TARGET].subtitle = "Connect or activate a storage device, then retry";
    } else {
        menus[PAGE_TARGET].count = target_device_count;
        menus[PAGE_TARGET].subtitle = "Choose an available storage device to erase and install";
    }
    page = PAGE_TARGET;
}

/* A reboot or power-off is delayed briefly so the user can cancel it.
 * The countdown uses CLOCK_MONOTONIC and is independent of wall-clock time. */
#define SYSTEM_ACTION_DURATION_MS 4000LL

static long long system_action_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static void begin_system_action(int poweroff) {
    system_action_poweroff = poweroff;
    system_action_return_page = page;
    system_action_started_ms = system_action_now_ms();
    system_action_seconds_left = (int)(SYSTEM_ACTION_DURATION_MS / 1000LL);
    progress_value = 0;
    page = PAGE_SYSTEM_ACTION;
}

static void cancel_system_action(void) {
    pending_boot_order = 0;
    page = system_action_return_page;
    system_action_started_ms = 0;
    system_action_seconds_left = 0;
    progress_value = 0;
}

/* Application workflow */
static void next_page(void) {
    switch (page) {
        case PAGE_WELCOME:
            refresh_welcome_menu();
            switch (menus[PAGE_WELCOME].selected) {
                case 0: open_wifi_page(); break;       /* Start installation */
                case 2:
#ifndef PIBRICK_TUI_NATIVE
                    if (ssh_server_active) {
                        page = PAGE_WELCOME;
                        open_terminal_requested = 1;
                    } else if (wifi_is_connected()) {
                        menus[PAGE_SSH_PROMPT].selected = 0;
                        page = PAGE_SSH_PROMPT;
                    } else
#endif
                    {
                        menus[PAGE_TERMINAL_PROMPT].selected = 0;
                        page = PAGE_TERMINAL_PROMPT;
                    }
                    break;
                case 4:
                    if (welcome_has_nvme) {
                        menus[PAGE_BOOT_SELECT].selected = 0;
                        page = PAGE_BOOT_SELECT;
                    } else {
                        begin_system_action(0); /* Reboot */
                    }
                    break;
                case 5:
                    if (welcome_has_nvme)
                        begin_system_action(0); /* Reboot */
                    else
                        begin_system_action(1); /* Power off */
                    break;
                case 6:
                    if (welcome_has_nvme)
                        begin_system_action(1); /* Power off */
                    break;
                default: break;                        /* Separators are not actions */
            }
            break;
        case PAGE_BOOT_SELECT:
            if (!installer_device_exists(PIBRICK_NVME_DEVICE_PATH)) {
                menus[PAGE_BOOT_SELECT].subtitle = "NVMe is no longer available";
                page = PAGE_WELCOME;
                refresh_welcome_menu();
                break;
            }
            /* BOOT_ORDER is evaluated from the least-significant nibble:
             * 0xF16 = NVMe (6), then eMMC/SD (1).
             * 0xF61 = eMMC/SD (1), then NVMe (6). */
            pending_boot_order = menus[PAGE_BOOT_SELECT].selected == 0
                               ? 0xF16u : 0xF61u;
            begin_system_action(0);
            break;
        case PAGE_TERMINAL_PROMPT:
            if (menus[PAGE_TERMINAL_PROMPT].selected == 0) {
                terminal_after_wifi = 1;
                open_wifi_page();
            } else if (menus[PAGE_TERMINAL_PROMPT].selected == 1) {
                terminal_after_wifi = 0;
                page = PAGE_WELCOME;
                open_terminal_requested = 1;
            } else {
                page = PAGE_WELCOME;
            }
            break;
        case PAGE_SSH_PROMPT:
            ssh_activation_requested = (menus[PAGE_SSH_PROMPT].selected == 0);
            page = PAGE_WELCOME;
            open_terminal_requested = 1;
            break;
        case PAGE_WIFI:
            /* The visual separator is a layout item, never an action. */
            if (menus[PAGE_WIFI].selected >= 0 &&
                menus[PAGE_WIFI].selected < menus[PAGE_WIFI].count &&
                strcmp(menus[PAGE_WIFI].items[menus[PAGE_WIFI].selected], "------") == 0)
                break;
#ifdef PIBRICK_TUI_NATIVE
            if (menus[PAGE_WIFI].selected == menus[PAGE_WIFI].count - 1) break;
            wifi_name = menus[PAGE_WIFI].selected == 1 ? "Workshop" :
                        menus[PAGE_WIFI].selected == 2 ? "Mobile Hotspot" :
                        menus[PAGE_WIFI].selected == 4 ? "Other network" : "piBrick-Home";
            wifi_manual_entry = 0;
#else
            if (menus[PAGE_WIFI].selected == menus[PAGE_WIFI].count - 1) {
                menus[PAGE_WIFI].subtitle = "Scanning for wireless networks...";
                ui_loading_message = "Scanning for nearby Wi-Fi networks...";
                ui_loading = 1;
                draw_screen();
                int result = wifi_scan_networks();
                ui_loading = 0;
                if (result < 0) menus[PAGE_WIFI].subtitle = wifi_last_error();
                draw_screen();
                break;
            }
            if (menus[PAGE_WIFI].selected == menus[PAGE_WIFI].count - 2) {
                wifi_manual_entry = 1;
                wifi_ssid_input[0] = '\0';
                wifi_ssid_len = 0;
                page = PAGE_SSID;
                break;
            }
            wifi_manual_entry = 0;
            if (wifi_select_network(menus[PAGE_WIFI].selected) != 0) {
                menus[PAGE_WIFI].subtitle = wifi_last_error();
                draw_screen();
                break;
            }
            wifi_restore_selected_password();
            if (wifi_selected_security == WIFI_SECURITY_OPEN) {
                page = PAGE_CONNECTING;
                wifi_connection_attempted = 0;
            } else {
                page = PAGE_PASSWORD;
            }
            break;
#endif
            memset(wifi_password, 0, sizeof(wifi_password));
            wifi_password_len = 0;
            page = PAGE_PASSWORD; break;
        case PAGE_SSID:
            if (wifi_ssid_len > 0) {
#ifndef PIBRICK_TUI_NATIVE
                wifi_select_manual(wifi_ssid_input);
                wifi_restore_selected_password();
#else
                wifi_name = wifi_ssid_input;
                memset(wifi_password, 0, sizeof(wifi_password));
                wifi_password_len = 0;
#endif
                page = PAGE_PASSWORD;
            }
            break;
        case PAGE_PASSWORD:
            page = PAGE_CONNECTING;
            demo_tick = 0;
            wifi_connection_attempted = 0;
            break;
        case PAGE_CONNECTING:
#ifdef PIBRICK_TUI_NATIVE
            open_release_page();
#endif
            break;
        case PAGE_RELEASE:
            if (release_count <= 0) {
                ui_loading_message = "Fetching available releases from GitHub...";
                ui_loading = 1;
                draw_screen();
                release_count = load_releases();
                ui_loading = 0;
                if (release_count > 0) {
                    menus[PAGE_RELEASE].subtitle = "Choose a release to install - latest is listed first";
                    draw_screen();
                } else {
                    menus[PAGE_RELEASE].subtitle = "Unable to load releases. Check network and retry.";
                    menus[PAGE_RELEASE].items[0] = "Retry loading releases";
                    menus[PAGE_RELEASE].count = 1;
                    menus[PAGE_RELEASE].selected = 0;
                    draw_screen();
                }
                break;
            }
            if (menus[PAGE_RELEASE].selected >= 0 && menus[PAGE_RELEASE].selected < release_count) {
                int index = menus[PAGE_RELEASE].selected;
                release_name = release_versions[index];
                menus[PAGE_RELEASE].subtitle = "Checking available GNOME and Minimal images...";
                ui_loading_message = "Checking release assets and SHA-256 checksums...";
                ui_loading = 1;
                draw_screen();
                int available = load_release_assets(index);
                ui_loading = 0;
                if (available <= 0) {
                    menus[PAGE_RELEASE].subtitle = available < 0
                        ? "Unable to inspect release assets. Check network and retry."
                        : "This release has no supported GNOME or Minimal images.";
                    draw_screen();
                    break;
                }
                snprintf(edition_menu_labels[0], sizeof(edition_menu_labels[0]),
                         release_editions[0].available
                             ? "GNOME                 %s"
                             : "GNOME       [Not available]",
                         release_editions[0].image_size_label[0]
                             ? release_editions[0].image_size_label : "Size unknown");
                snprintf(edition_menu_labels[1], sizeof(edition_menu_labels[1]),
                         release_editions[1].available
                             ? "Minimal               %s"
                             : "Minimal     [Not available]",
                         release_editions[1].image_size_label[0]
                             ? release_editions[1].image_size_label : "Size unknown");
                menus[PAGE_EDITION].items[0] = edition_menu_labels[0];
                menus[PAGE_EDITION].items[1] = edition_menu_labels[1];
                selected_edition_index = release_editions[0].available ? 0 : 1;
                menus[PAGE_EDITION].selected = selected_edition_index;
                menus[PAGE_EDITION].subtitle = "Choose an available piBrick OS edition";
                page = PAGE_EDITION;
            }
            break;
        case PAGE_EDITION:
            selected_edition_index = menus[PAGE_EDITION].selected;
            if (selected_edition_index < 0 || selected_edition_index > 1 ||
                !release_editions[selected_edition_index].available) break;
            edition_name = selected_edition_index == 0 ? "GNOME" : "Minimal";
            open_target_page();
            break;
        case PAGE_TARGET:
            /* Recheck immediately before accepting the target selection. */
            if (menus[PAGE_TARGET].count == 1 && target_device_count == 0) {
                open_target_page();
                break;
            }
            if (menus[PAGE_TARGET].selected < 0 ||
                menus[PAGE_TARGET].selected >= target_device_count) break;
            target_name = target_device_names[menus[PAGE_TARGET].selected];
            target_device_path = target_device_paths[menus[PAGE_TARGET].selected];
            if (!installer_device_exists(target_device_path)) {
                open_target_page();
                break;
            }
            page = PAGE_CONFIRM;
            break;
        case PAGE_CONFIRM:
            if (menus[PAGE_CONFIRM].selected == 1) {
                open_target_page();
                break;
            }
            /* A removable target may disappear while the confirmation page is
             * open. Never proceed with a stale device selection. */
            if (!installer_device_exists(target_device_path)) {
                open_target_page();
                break;
            }
            download_attempted = 0;
            download_failed = 0;
            flash_attempted = 0;
            flash_failed = 0;
            verify_attempted = 0;
            verify_failed = 0;
            flash_error[0] = '\0';
            download_error[0] = '\0';
            menus[PAGE_DOWNLOAD].subtitle = "Preparing image download...";
            page = PAGE_DOWNLOAD;
            progress_value = 0;
            break;
        case PAGE_DOWNLOAD:
            if (download_failed) {
                download_attempted = 0;
                download_failed = 0;
                download_error[0] = '\0';
                menus[PAGE_DOWNLOAD].subtitle = "Resuming image download...";
                progress_value = 0;
                draw_screen();
            } else if (downloaded_image_path[0]) {
                page = PAGE_FLASH;
                progress_value = 0;
            }
            break;
        case PAGE_FLASH:
            if (flash_failed) {
                flash_attempted = 0;
                flash_failed = 0;
                flash_error[0] = '\0';
                menus[PAGE_FLASH].subtitle = "Retrying image write...";
                progress_value = 0;
                draw_screen();
            }
            break;
        case PAGE_VERIFY:
            if (verify_failed) {
                verify_attempted = 0;
                verify_failed = 0;
                flash_error[0] = '\0';
                menus[PAGE_VERIFY].subtitle = "Retrying readback verification...";
                progress_value = 0;
                draw_screen();
            } else {
                page = PAGE_SUCCESS;
            }
            break;
        case PAGE_SUCCESS:
            if (menus[PAGE_SUCCESS].selected == 0) {
                pending_boot_order = 0;
                if (installer_device_exists(PIBRICK_NVME_DEVICE_PATH)) {
                    pending_boot_order = strcmp(target_device_path,
                                                PIBRICK_NVME_DEVICE_PATH) == 0
                                       ? 0xF16u : 0xF61u;
                }
                begin_system_action(0); /* Reboot into installed OS */
            } else if (menus[PAGE_SUCCESS].selected == 1) {
                pending_boot_order = 0;
                begin_system_action(0); /* Reboot without changing boot order */
            } else if (menus[PAGE_SUCCESS].selected == 2) {
                pending_boot_order = 0;
                begin_system_action(1); /* Power off */
            }
            break;
        default: break;
    }
}

static void back_page(void) {
    switch (page) {
        case PAGE_TERMINAL_PROMPT: page = PAGE_WELCOME; refresh_welcome_menu(); break;
        case PAGE_SSH_PROMPT: page = PAGE_WELCOME; refresh_welcome_menu(); break;
        case PAGE_BOOT_SELECT: page = PAGE_WELCOME; refresh_welcome_menu(); break;
        case PAGE_SYSTEM_ACTION: cancel_system_action(); break;
        case PAGE_WIFI: terminal_after_wifi = 0; page = PAGE_WELCOME; break;
        case PAGE_SSID: page = PAGE_WIFI; break;
        case PAGE_PASSWORD: page = wifi_manual_entry ? PAGE_SSID : PAGE_WIFI; break;
        case PAGE_CONNECTING: page = PAGE_PASSWORD; break;
        case PAGE_RELEASE: page = PAGE_WIFI; break;
        case PAGE_EDITION: page = PAGE_RELEASE; break;
        case PAGE_TARGET: page = PAGE_EDITION; break;
        case PAGE_CONFIRM: page = PAGE_TARGET; break;
        case PAGE_DOWNLOAD: page = PAGE_CONFIRM; break;
        case PAGE_FLASH: break; /* Never navigate away during or after a disk write attempt. */
        case PAGE_VERIFY: break; /* Do not leave while readback is running. */
        case PAGE_SUCCESS: break;
        default: break;
    }
}

static void move_selection(int direction) {
    Menu *m = &menus[page];
    if (m->count < 2) return;

    int next = m->selected;
    for (int attempt = 0; attempt < m->count; ++attempt) {
        next = (next + direction + m->count) % m->count;
        if ((page == PAGE_WELCOME || page == PAGE_WIFI) &&
            m->items[next] && strcmp(m->items[next], "------") == 0)
            continue;
        if (page != PAGE_EDITION || release_editions[next].available) {
            m->selected = next;
            return;
        }
    }
}

