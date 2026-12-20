#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/input-event-codes.h>
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define MAX_ITEMS 5
#define MOUSE_MOVE_THRESHOLD 40
#define MOUSE_DEBOUNCE_MS 150
#define ESC_TIMEOUT_MS 35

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

static struct termios original_termios;
static int terminal_configured;
static int running = 1;
static int mouse_fd = -1;
static int mouse_delta_y;
static long long mouse_ignore_until;
static Page page = PAGE_WELCOME;
static int progress_value;
static int demo_tick;
static const char *wifi_name = "piBrick-Home";
static const char *release_name = "0.1.0-BETA";
static const char *edition_name = "Full";
static const char *target_name = "eMMC / SD Card";
#define WIFI_PASSWORD_MAX 63
static char wifi_password[WIFI_PASSWORD_MAX + 1];
static size_t wifi_password_len;

static Menu menus[PAGE_COUNT] = {
    [PAGE_WELCOME] = {"Welcome to piBrick OS", "A simple installer for your piBrick device", {"Start installation", "Power off"}, 2, 0},
    [PAGE_WIFI] = {"Connect to Wi-Fi", "Select a wireless network", {"piBrick-Home       WPA2   [||||]", "Workshop           WPA2   [||| ]", "Mobile Hotspot     WPA2   [||  ]", "Other network...", "Rescan networks"}, 5, 0},
    [PAGE_PASSWORD] = {"Wi-Fi password", "Enter the password for the selected network", {NULL}, 0, 0},
    [PAGE_CONNECTING] = {"Connecting to Wi-Fi", "Please wait while the installer connects", {"Connecting to piBrick-Home..."}, 1, 0},
    [PAGE_RELEASE] = {"Select piBrick OS release", "Choose a release to install - latest is selected by default", {"0.1.0-BETA       Latest", "0.0.9             Previous", "0.0.8             Previous"}, 3, 0},
    [PAGE_EDITION] = {"Select edition", "Choose which piBrick OS image to install", {"Full              Recommended", "Minimal"}, 2, 0},
    [PAGE_TARGET] = {"Select installation target", "Choose the storage device to erase and install", {"eMMC / SD Card    32 GB - Internal", "NVMe              256 GB - PCIe"}, 2, 0},
    [PAGE_CONFIRM] = {"Ready to install", "Review your selections before continuing", {"Start installation", "Go back"}, 2, 0},
    [PAGE_DOWNLOAD] = {"Downloading piBrick OS", "Downloading the selected image", {"Please keep your device powered on"}, 1, 0},
    [PAGE_FLASH] = {"Installing piBrick OS", "Writing image to selected storage", {"Do not power off your device"}, 1, 0},
    [PAGE_VERIFY] = {"Verifying installation", "Checking the written image", {"Please wait..."}, 1, 0},
    [PAGE_SUCCESS] = {"Installation complete!", "piBrick OS has been installed successfully", {"Reboot device", "Power off"}, 2, 0}
};

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void restore_terminal(void) {
    if (terminal_configured) {
        printf("\033[0m\033[?25h\033[?1000l\033[?1002l\033[?1006l\033[?1049l");
        fflush(stdout);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &original_termios);
        terminal_configured = 0;
    }
    if (mouse_fd >= 0) { close(mouse_fd); mouse_fd = -1; }
}

static void handle_signal(int sig) {
    (void)sig;
    running = 0;
}

static int terminal_size(int *rows, int *cols) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) < 0 || ws.ws_col == 0 || ws.ws_row == 0) return -1;
    *rows = ws.ws_row;
    *cols = ws.ws_col;
    return 0;
}

static void move_to(int row, int col) { printf("\033[%d;%dH", row, col); }
static void clear_screen(void) { printf("\033[2J\033[H"); }

static void center_text(int row, int width, const char *text, const char *style) {
    int len = (int)strlen(text);
    int col = (width - len) / 2 + 1;
    if (col < 1) col = 1;
    move_to(row, col);
    printf("%s%s\033[0m", style, text);
}

static void draw_header(int width) {
    (void)width;
    /* The page title is the heading; no redundant colored top bar. */
}

static void draw_footer(int rows, int cols) {
    move_to(rows - 1, 1);
    printf("\033[90m");
    for (int i = 0; i < cols - 1; ++i) putchar('-');

    /* Keep footer text short and avoid writing into the terminal's final
       column, which can trigger automatic wrapping on some consoles. */
    center_text(rows, cols, "piBrick OS Installer", "\033[90m");
}

static void draw_menu_item(const Menu *m, int index, int cols, int top) {
    int card_width = cols < 58 ? cols - 4 : 54;
    int card_x = (cols - card_width) / 2 + 1;
    int row = top + 5 + index * 3;

    move_to(row, 1);
    printf("\033[2K");
    move_to(row, card_x);

    if (index == m->selected) {
        printf("\033[38;5;214;1m");
        printf("  >  %-*.*s", card_width - 5, card_width - 5, m->items[index]);
        printf("\033[0m");
    } else {
        printf("\033[97m     %.*s\033[0m", card_width - 5, m->items[index]);
    }
}

static void redraw_menu_items(Page p, int rows, int cols, int top) {
    Menu *m = &menus[p];
    int first_row = top + 5;
    int last_row = rows - 4;

    /* Clear the whole menu viewport, including any stale rows from prior paints. */
    for (int row = first_row; row < last_row; ++row) {
        move_to(row, 1);
        printf("\033[2K");
    }

    /* Repaint every item at its canonical row. */
    for (int i = 0; i < m->count; ++i) {
        int row = first_row + i * 3;
        if (row >= last_row) break;
        draw_menu_item(m, i, cols, top);
    }
}

static void draw_menu(Page p, int rows, int cols, int top) {
    Menu *m = &menus[p];
    center_text(top, cols, m->title, "\033[1;97m");
    center_text(top + 2, cols, m->subtitle, "\033[36m");

    for (int i = 0; i < m->count; ++i) {
        int row = top + 5 + i * 3;
        if (row >= rows - 4) break;
        draw_menu_item(m, i, cols, top);
    }
}

static void draw_password_page(int rows, int cols) {
    char masked[WIFI_PASSWORD_MAX + 2];
    size_t n = wifi_password_len;

    for (size_t i = 0; i < n; ++i) masked[i] = '*';
    masked[n] = '_';
    masked[n + 1] = '\0';

    center_text(4, cols, menus[PAGE_PASSWORD].title, "\033[1;97m");
    {
        char subtitle[160];
        snprintf(subtitle, sizeof(subtitle), "Password for %s", wifi_name);
        center_text(6, cols, subtitle, "\033[36m");
    }

    move_to(rows / 2, 1);
    printf("\033[2K");
    {
        char field[WIFI_PASSWORD_MAX + 32];
        snprintf(field, sizeof(field), "[ %-20s ]", masked);
        center_text(rows / 2, cols, field, "\033[38;5;214;1m");
    }
    center_text(rows / 2 + 2, cols, "Type password, Enter to connect", "\033[90m");
}

static void redraw_password_field(int rows, int cols) {
    draw_password_page(rows, cols);
    draw_footer(rows, cols);
    fflush(stdout);
}

static void draw_summary(int row, int cols) {
    char line[200];
    snprintf(line, sizeof(line), "Wi-Fi: %s    Release: %s    Edition: %s", wifi_name, release_name, edition_name);
    center_text(row, cols, line, "\033[36m");
    snprintf(line, sizeof(line), "Target: %s", target_name);
    center_text(row + 1, cols, line, "\033[36m");
}

static void draw_progress(int rows, int cols, const char *label) {
    int bar_width = cols < 50 ? cols - 8 : 42;
    int x = (cols - bar_width) / 2 + 1;
    int row = rows / 2 + 2;
    int filled = (bar_width - 2) * progress_value / 100;
    char pct[16];
    center_text(row - 2, cols, label, "\033[36m");
    move_to(row, x); putchar('[');
    for (int i = 0; i < bar_width - 2; ++i) printf("%s ", i < filled ? "\033[42m" : "\033[100m");
    printf("\033[0m]");
    snprintf(pct, sizeof(pct), "%d%%", progress_value);
    center_text(row + 2, cols, pct, "\033[1;97m");
}


static void draw_progress_update(int rows, int cols) {
    int bar_width = cols < 50 ? cols - 8 : 42;
    int x = (cols - bar_width) / 2 + 1;
    int row = rows / 2 + 2;
    int filled = (bar_width - 2) * progress_value / 100;
    char pct[16];

    move_to(row, x);
    putchar('[');
    for (int i = 0; i < bar_width - 2; ++i) {
        printf("%s ", i < filled ? "\033[42m" : "\033[100m");
    }
    printf("\033[0m]");
    snprintf(pct, sizeof(pct), "%d%%", progress_value);
    move_to(row + 2, 1);
    printf("\033[2K");
    center_text(row + 2, cols, pct, "\033[1;97m");
    fflush(stdout);
}

static void draw_screen(void) {
    int rows = 24, cols = 80;
    terminal_size(&rows, &cols);
    clear_screen();
    if (rows < 20 || cols < 50) {
        center_text(rows / 2, cols, "Terminal is too small", "\033[1;97m");
        center_text(rows / 2 + 2, cols, "Please use at least 50 columns x 20 rows", "\033[36m");
        fflush(stdout); return;
    }
    draw_header(cols);
    if (page == PAGE_DOWNLOAD || page == PAGE_FLASH || page == PAGE_VERIFY) {
        const char *label = page == PAGE_DOWNLOAD ? "Downloading piBrick OS Full image..." : page == PAGE_FLASH ? "Writing image to selected storage..." : "Verifying written image...";
        center_text(5, cols, menus[page].title, "\033[1;97m");
        center_text(7, cols, menus[page].subtitle, "\033[36m");
        draw_progress(rows, cols, label);
        center_text(rows - 4, cols, "Please keep your device powered on", "\033[90m");
    } else if (page == PAGE_PASSWORD) {
        draw_password_page(rows, cols);
    } else if (page == PAGE_CONNECTING) {
        draw_menu(page, rows, cols, 5);
        center_text(rows - 4, cols, "Connecting...", "\033[36m");
    } else {
        draw_menu(page, rows, cols, 4);
        if (page == PAGE_CONFIRM) draw_summary(rows - 7, cols);
        if (page == PAGE_SUCCESS) center_text(rows - 4, cols, "Your device is ready to use.", "\033[32m");
    }
    draw_footer(rows, cols);
    fflush(stdout);
}

static void next_page(void) {
    switch (page) {
        case PAGE_WELCOME: page = menus[PAGE_WELCOME].selected == 1 ? PAGE_SUCCESS : PAGE_WIFI; break;
        case PAGE_WIFI:
            if (menus[PAGE_WIFI].selected == 4) break;
            wifi_name = menus[PAGE_WIFI].selected == 1 ? "Workshop" : menus[PAGE_WIFI].selected == 2 ? "Mobile Hotspot" : menus[PAGE_WIFI].selected == 3 ? "Other network" : "piBrick-Home";
            memset(wifi_password, 0, sizeof(wifi_password));
            wifi_password_len = 0;
            page = PAGE_PASSWORD; break;
        case PAGE_PASSWORD: page = PAGE_CONNECTING; demo_tick = 0; break;
        case PAGE_CONNECTING: page = PAGE_RELEASE; break;
        case PAGE_RELEASE: release_name = menus[PAGE_RELEASE].selected == 0 ? "0.1.0-BETA" : menus[PAGE_RELEASE].selected == 1 ? "0.0.9" : "0.0.8"; page = PAGE_EDITION; break;
        case PAGE_EDITION: edition_name = menus[PAGE_EDITION].selected == 0 ? "Full" : "Minimal"; page = PAGE_TARGET; break;
        case PAGE_TARGET: target_name = menus[PAGE_TARGET].selected == 0 ? "eMMC / SD Card" : "NVMe"; page = PAGE_CONFIRM; break;
        case PAGE_CONFIRM: if (menus[PAGE_CONFIRM].selected == 1) { page = PAGE_TARGET; break; } page = PAGE_DOWNLOAD; progress_value = 0; break;
        case PAGE_DOWNLOAD: page = PAGE_FLASH; progress_value = 0; break;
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
    m->selected = (m->selected + direction + m->count) % m->count;
}

static int supports_mouse(int fd) {
    unsigned long evbits[(EV_MAX + sizeof(long) * 8) / (sizeof(long) * 8)] = {0};
    unsigned long relbits[(REL_MAX + sizeof(long) * 8) / (sizeof(long) * 8)] = {0};
    unsigned long keybits[(KEY_MAX + sizeof(long) * 8) / (sizeof(long) * 8)] = {0};
    if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits) < 0) return 0;
    if (!((evbits[EV_REL / (sizeof(long) * 8)] >> (EV_REL % (sizeof(long) * 8))) & 1)) return 0;
    if (!((evbits[EV_KEY / (sizeof(long) * 8)] >> (EV_KEY % (sizeof(long) * 8))) & 1)) return 0;
    if (ioctl(fd, EVIOCGBIT(EV_REL, sizeof(relbits)), relbits) < 0) return 0;
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits) < 0) return 0;
    return ((relbits[REL_Y / (sizeof(long) * 8)] >> (REL_Y % (sizeof(long) * 8))) & 1) &&
           ((keybits[BTN_LEFT / (sizeof(long) * 8)] >> (BTN_LEFT % (sizeof(long) * 8))) & 1);
}

static void find_mouse(void) {
    DIR *dir = opendir("/dev/input");
    struct dirent *entry;
    if (!dir) return;
    while ((entry = readdir(dir)) != NULL) {
        if (strncmp(entry->d_name, "event", 5) != 0) continue;
        char path[512];
        snprintf(path, sizeof(path), "/dev/input/%s", entry->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        if (supports_mouse(fd)) { mouse_fd = fd; break; }
        close(fd);
    }
    closedir(dir);
}

static void handle_mouse_events(void) {
    struct input_event ev;
    while (read(mouse_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        long long now = now_ms();

        /* Discard every mouse event during the short post-action debounce. */
        if (now < mouse_ignore_until) continue;

        if (ev.type == EV_REL && ev.code == REL_Y) {
            mouse_delta_y += ev.value;
            if (mouse_delta_y >= MOUSE_MOVE_THRESHOLD) {
                move_selection(1);
                mouse_delta_y = 0;
                mouse_ignore_until = now + MOUSE_DEBOUNCE_MS;
            } else if (mouse_delta_y <= -MOUSE_MOVE_THRESHOLD) {
                move_selection(-1);
                mouse_delta_y = 0;
                mouse_ignore_until = now + MOUSE_DEBOUNCE_MS;
            }
        } else if (ev.type == EV_KEY && ev.value == 1 && ev.code == BTN_LEFT) {
            next_page();
            mouse_delta_y = 0;
            mouse_ignore_until = now + MOUSE_DEBOUNCE_MS;
        } else if (ev.type == EV_KEY && ev.value == 1 && ev.code == BTN_RIGHT) {
            back_page();
            mouse_delta_y = 0;
            mouse_ignore_until = now + MOUSE_DEBOUNCE_MS;
        }
    }
}

static int read_key(void) {
    unsigned char c;
    ssize_t n = read(STDIN_FILENO, &c, 1);
    if (n != 1) return -1;
    if (c == 27) {
        struct pollfd pfd = {STDIN_FILENO, POLLIN, 0};
        if (poll(&pfd, 1, ESC_TIMEOUT_MS) <= 0) return 27;
        unsigned char seq[2];
        if (read(STDIN_FILENO, &seq[0], 1) != 1) return 27;
        if (seq[0] != '[') return 27;
        if (read(STDIN_FILENO, &seq[1], 1) != 1) return 27;
        if (seq[1] == 'A') return 1001;
        if (seq[1] == 'B') return 1002;
        return -1;
    }
    if (c == '\n' || c == '\r') return 13;
    return c;
}

static void configure_terminal(void) {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        fprintf(stderr, "Run this program from a terminal.\n");
        exit(EXIT_FAILURE);
    }
    if (tcgetattr(STDIN_FILENO, &original_termios) < 0) { perror("tcgetattr"); exit(EXIT_FAILURE); }
    struct termios raw = original_termios;
    raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
    raw.c_iflag &= (tcflag_t)~(IXON | ICRNL);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) < 0) { perror("tcsetattr"); exit(EXIT_FAILURE); }
    terminal_configured = 1;
    printf("\033[?1049h\033[?25l\033[?1000h\033[?1002h\033[?1006h");
    fflush(stdout);
}

int main(void) {
    (void)setlocale(LC_ALL, "");
    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);
    configure_terminal();
    atexit(restore_terminal);
    find_mouse();
    if (mouse_fd < 0) fprintf(stderr, "No relative mouse found in /dev/input; keyboard navigation remains available.\n");

    draw_screen();

    while (running) {
        Page old_page = page;
        int old_selected = menus[page].selected;
        int old_progress = progress_value;
        size_t old_password_len = wifi_password_len;
        int rows = 24, cols = 80;

        struct pollfd fds[2];
        nfds_t count = 1;
        fds[0].fd = STDIN_FILENO;
        fds[0].events = POLLIN;
        if (mouse_fd >= 0) {
            fds[1].fd = mouse_fd;
            fds[1].events = POLLIN;
            count = 2;
        }

        int result = poll(fds, count, 100);
        if (result > 0 && (fds[0].revents & POLLIN)) {
            int key = read_key();
            /* A keyboard action starts a fresh mouse gesture. */
            mouse_delta_y = 0;
            mouse_ignore_until = now_ms() + MOUSE_DEBOUNCE_MS;
            if (page == PAGE_PASSWORD) {
                if (key == 27) {
                    back_page();
                } else if (key == 13) {
                    if (wifi_password_len > 0) next_page();
                } else if (key == 8 || key == 127) {
                    if (wifi_password_len > 0) {
                        wifi_password[--wifi_password_len] = '\0';
                    }
                } else if (key >= 32 && key <= 126 &&
                           wifi_password_len < WIFI_PASSWORD_MAX) {
                    wifi_password[wifi_password_len++] = (char)key;
                    wifi_password[wifi_password_len] = '\0';
                }
            } else if (key == 1001) move_selection(-1);
            else if (key == 1002) move_selection(1);
            else if (key == 27) back_page();
            else if (key == 13 || key == ' ') next_page();
            else if (key >= '1' && key <= '9') {
                int item = key - '1';
                if (item < menus[page].count) {
                    menus[page].selected = item;
                    next_page();
                }
            } else if (key == 'q' || key == 'Q') {
                running = 0;
            }
        }

        if (count == 2 && (fds[1].revents & POLLIN)) {
            handle_mouse_events();
        }

        if (result == 0) {
            if (page == PAGE_CONNECTING && ++demo_tick > 8) {
                page = PAGE_RELEASE;
                demo_tick = 0;
            }
            if (page == PAGE_DOWNLOAD || page == PAGE_FLASH || page == PAGE_VERIFY) {
                progress_value += 2;
                if (progress_value >= 100) {
                    progress_value = 100;
                    next_page();
                }
            }
        }

        if (!running) break;

        if (page != old_page) {
            draw_screen();
        } else if (page == PAGE_PASSWORD && wifi_password_len != old_password_len) {
            if (terminal_size(&rows, &cols) == 0 && rows >= 20 && cols >= 50)
                redraw_password_field(rows, cols);
        } else if (menus[page].selected != old_selected) {
            if (terminal_size(&rows, &cols) == 0 && rows >= 20 && cols >= 50) {
                int top = page == PAGE_CONNECTING ? 5 : 4;
                (void)old_selected;
                redraw_menu_items(page, rows, cols, top);
                fflush(stdout);
            }
        } else if (progress_value != old_progress &&
                   (page == PAGE_DOWNLOAD || page == PAGE_FLASH || page == PAGE_VERIFY)) {
            if (terminal_size(&rows, &cols) == 0 && rows >= 20 && cols >= 50) {
                draw_progress_update(rows, cols);
            }
        }
    }
    return 0;
}
