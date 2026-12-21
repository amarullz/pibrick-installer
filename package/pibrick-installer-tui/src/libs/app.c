/* piBrick Installer application state and workflow.
 * Included by installer_tui.c; do not compile this file separately.
 */

#define MAX_ITEMS 8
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
    PAGE_WELCOME, PAGE_WIFI, PAGE_PASSWORD, PAGE_CONNECTING,
    PAGE_RELEASE, PAGE_EDITION, PAGE_TARGET, PAGE_CONFIRM,
    PAGE_DOWNLOAD, PAGE_FLASH, PAGE_VERIFY, PAGE_SUCCESS, PAGE_COUNT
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
    int available;
} ReleaseEdition;

static struct termios original_termios;
static int terminal_configured;
static int running = 1;
static int open_terminal_requested;
#ifndef PIBRICK_TUI_DISABLE_MOUSE
static int mouse_fd = -1;
static int mouse_delta_y;
static long long mouse_ignore_until;
#endif
static Page page = PAGE_WELCOME;
static int progress_value;
/* Suppress menu rendering while synchronous online operations are running. */
static int ui_loading;
static const char *ui_loading_message = "Please wait...";
static int demo_tick;
static const char *wifi_name = "piBrick-Home";
static const char *release_name = "";
static char release_versions[MAX_ITEMS][64];
static char release_tags[MAX_ITEMS][128];
static char release_labels[MAX_ITEMS][128];
static int release_count;
static ReleaseEdition release_editions[2];
static int selected_edition_index;
static int download_attempted;
static int download_failed;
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

static Menu menus[PAGE_COUNT] = {
    [PAGE_WELCOME] = {"Welcome to piBrick OS", "A simple installer for your piBrick device", {"Start installation", "------", "Open Terminal", "------", "Reboot", "Power off"}, 6, 0},
    [PAGE_WIFI] = {"Connect to Wi-Fi", "Select a wireless network", {"piBrick-Home       WPA2   [||||]", "Workshop           WPA2   [||| ]", "Mobile Hotspot     WPA2   [||  ]", "Other network...", "Rescan networks"}, 5, 0},
    [PAGE_PASSWORD] = {"Wi-Fi password", "Enter the password for the selected network", {NULL}, 0, 0},
    [PAGE_CONNECTING] = {"Connecting to Wi-Fi", "Please wait while the installer connects", {"Connecting to piBrick-Home..."}, 1, 0},
    [PAGE_RELEASE] = {"Select piBrick OS release", "Loading available releases from GitHub...", {"Loading releases..."}, 1, 0},
    [PAGE_EDITION] = {"Select edition", "Choose which piBrick OS image to install", {"GNOME", "Minimal"}, 2, 0},
    [PAGE_TARGET] = {"Select installation target", "Choose the storage device to erase and install", {"eMMC / SD Card    32 GB - Internal", "NVMe              256 GB - PCIe"}, 2, 0},
    [PAGE_CONFIRM] = {"Ready to install", "Review your selections before continuing", {"Start installation", "Go back"}, 2, 0},
    [PAGE_DOWNLOAD] = {"Downloading piBrick OS", "Press C to stop the download", {"C  Stop download"}, 1, 0},
    [PAGE_FLASH] = {"Installing piBrick OS", "Writing image to selected storage", {"Do not power off your device"}, 1, 0},
    [PAGE_VERIFY] = {"Verifying installation", "Checking the written image", {"Please wait..."}, 1, 0},
    [PAGE_SUCCESS] = {"Installation complete!", "piBrick OS has been installed successfully", {"Reboot device", "Power off"}, 2, 0}
};

/* Implemented in libs/release.c and libs/ui.c. */
static int load_releases(void);
static int load_release_assets(int release_index);
static void draw_screen(void);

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

/* Application workflow */
static void next_page(void) {
    switch (page) {
        case PAGE_WELCOME:
            switch (menus[PAGE_WELCOME].selected) {
                case 0: page = PAGE_WIFI; break;       /* Start installation */
                case 2: open_terminal_requested = 1; break; /* Open an interactive child shell */
                case 4: running = 0; break;            /* Reboot action hook */
                case 5: running = 0; break;            /* Power-off action hook */
                default: break;                        /* Separators are not actions */
            }
            break;
        case PAGE_WIFI:
            if (menus[PAGE_WIFI].selected == 4) break;
            wifi_name = menus[PAGE_WIFI].selected == 1 ? "Workshop" : menus[PAGE_WIFI].selected == 2 ? "Mobile Hotspot" : menus[PAGE_WIFI].selected == 3 ? "Other network" : "piBrick-Home";
            memset(wifi_password, 0, sizeof(wifi_password));
            wifi_password_len = 0;
            page = PAGE_PASSWORD; break;
        case PAGE_PASSWORD: page = PAGE_CONNECTING; demo_tick = 0; break;
        case PAGE_CONNECTING: open_release_page(); break;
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
                menus[PAGE_EDITION].items[0] = release_editions[0].available
                    ? "GNOME" : "GNOME  [Not available]";
                menus[PAGE_EDITION].items[1] = release_editions[1].available
                    ? "Minimal" : "Minimal  [Not available]";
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
        case PAGE_FLASH: page = PAGE_VERIFY; progress_value = 0; break;
        case PAGE_VERIFY: page = PAGE_SUCCESS; break;
        case PAGE_SUCCESS: running = 0; break;
        default: break;
    }
}

static void back_page(void) {
    switch (page) {
        case PAGE_WIFI: page = PAGE_WELCOME; break;
        case PAGE_PASSWORD: page = PAGE_WIFI; break;
        case PAGE_CONNECTING: page = PAGE_PASSWORD; break;
        case PAGE_RELEASE: page = PAGE_WIFI; break;
        case PAGE_EDITION: page = PAGE_RELEASE; break;
        case PAGE_TARGET: page = PAGE_EDITION; break;
        case PAGE_CONFIRM: page = PAGE_TARGET; break;
        case PAGE_DOWNLOAD: page = PAGE_CONFIRM; break;
        case PAGE_FLASH: page = PAGE_DOWNLOAD; break;
        case PAGE_VERIFY: page = PAGE_FLASH; break;
        case PAGE_SUCCESS: page = PAGE_VERIFY; break;
        default: break;
    }
}

static void move_selection(int direction) {
    Menu *m = &menus[page];
    if (m->count < 2) return;

    int next = m->selected;
    for (int attempt = 0; attempt < m->count; ++attempt) {
        next = (next + direction + m->count) % m->count;
        if (page == PAGE_WELCOME && strcmp(m->items[next], "------") == 0)
            continue;
        if (page != PAGE_EDITION || release_editions[next].available) {
            m->selected = next;
            return;
        }
    }
}

