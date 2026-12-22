/* Keyboard and evdev mouse input handling.
 * Included by installer_tui.c; do not compile this file separately.
 */

#ifndef PIBRICK_TUI_DISABLE_MOUSE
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
            if (mouse_delta_y >= MOUSE_MOVE_THRESHOLD ||
                mouse_delta_y <= -MOUSE_MOVE_THRESHOLD) {
                if (help_open) {
                    /* Dismiss help without navigating the obscured menu. */
                    help_open = 0;
                } else {
                    move_selection(mouse_delta_y > 0 ? 1 : -1);
                }
                mouse_delta_y = 0;
                mouse_ignore_until = now + MOUSE_DEBOUNCE_MS;
            }
        } else if (ev.type == EV_KEY && ev.value == 1 &&
                   (ev.code == BTN_LEFT || ev.code == BTN_RIGHT)) {
            if (help_open) {
                /* A click dismisses help; it must not activate hidden items. */
                help_open = 0;
            } else if (ev.code == BTN_LEFT) {
                next_page();
            } else {
                back_page();
            }
            mouse_delta_y = 0;
            mouse_ignore_until = now + MOUSE_DEBOUNCE_MS;
        }
    }
}

#endif /* !PIBRICK_TUI_DISABLE_MOUSE */

/* Keep display brightness responsive independently of the TUI. This worker
 * continues running while the installer launches its interactive shell. */
#ifndef PIBRICK_TUI_NATIVE
#define PIBRICK_BACKLIGHT_PATH "/sys/class/backlight/pibrick-backlight"
#define BRIGHTNESS_STEP_DIVISOR 20

static int brightness_read_max(void) {
    char path[256];
    char buffer[64];
    snprintf(path, sizeof(path), "%s/max_brightness", PIBRICK_BACKLIGHT_PATH);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buffer, sizeof(buffer) - 1);
    close(fd);
    if (n <= 0) return -1;
    buffer[n] = '\0';
    long value = strtol(buffer, NULL, 10);
    return value > 0 && value <= 2147483647L ? (int)value : -1;
}

static void brightness_write(int value, int maximum) {
    char path[256];
    char buffer[64];
    int length;
    snprintf(path, sizeof(path), "%s/brightness", PIBRICK_BACKLIGHT_PATH);
    int fd = open(path, O_WRONLY);
    if (fd < 0) return;
    if (value < 0) value = 0;
    if (value > maximum) value = maximum;
    length = snprintf(buffer, sizeof(buffer), "%d\n", value);
    ssize_t written = write(fd, buffer, (size_t)length);
    if (written < 0 || written != length) {
        /* Brightness update failed or was incomplete. */
    }
    close(fd);
}

typedef struct {
    int fd;
    int high_resolution;
    int wheel_remainder;
} BrightnessMouse;

static int brightness_mouse_supports_wheel(int fd, int *high_resolution) {
    unsigned long evbits[(EV_MAX + sizeof(long) * 8) / (sizeof(long) * 8)] = {0};
    unsigned long relbits[(REL_MAX + sizeof(long) * 8) / (sizeof(long) * 8)] = {0};
    if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits) < 0 ||
        ioctl(fd, EVIOCGBIT(EV_REL, sizeof(relbits)), relbits) < 0)
        return 0;
    if (!((evbits[EV_REL / (sizeof(long) * 8)] >> (EV_REL % (sizeof(long) * 8))) & 1))
        return 0;
#ifdef REL_WHEEL_HI_RES
    *high_resolution =
        ((relbits[REL_WHEEL_HI_RES / (sizeof(long) * 8)] >>
          (REL_WHEEL_HI_RES % (sizeof(long) * 8))) & 1) != 0;
#else
    *high_resolution = 0;
#endif
    if (*high_resolution) return 1;
    return ((relbits[REL_WHEEL / (sizeof(long) * 8)] >>
             (REL_WHEEL % (sizeof(long) * 8))) & 1) != 0;
}

static void brightness_mouse_worker(void) {
    BrightnessMouse mice[64];
    int count = 0;
    int maximum = brightness_read_max();
    int brightness = maximum > 0 ? maximum / 2 : -1;
    pid_t parent = getppid();

    if (maximum <= 0) _exit(EXIT_SUCCESS);
    brightness_write(brightness, maximum);

    DIR *dir = opendir("/dev/input");
    if (dir) {
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL && count < 64) {
            if (strncmp(entry->d_name, "event", 5) != 0) continue;
            char path[512];
            int high_resolution = 0;
            snprintf(path, sizeof(path), "/dev/input/%s", entry->d_name);
            int fd = open(path, O_RDONLY | O_NONBLOCK);
            if (fd < 0) continue;
            if (brightness_mouse_supports_wheel(fd, &high_resolution)) {
                mice[count].fd = fd;
                mice[count].high_resolution = high_resolution;
                mice[count].wheel_remainder = 0;
                ++count;
            } else {
                close(fd);
            }
        }
        closedir(dir);
    }

    struct pollfd pollfds[64];
    for (int i = 0; i < count; ++i) {
        pollfds[i].fd = mice[i].fd;
        pollfds[i].events = POLLIN;
        pollfds[i].revents = 0;
    }

    for (;;) {
        if (getppid() != parent) break;
        int result = poll(pollfds, (nfds_t)count, 500);
        if (result <= 0) continue;

        for (int i = 0; i < count; ++i) {
            if (!(pollfds[i].revents & POLLIN)) continue;
            struct input_event ev;
            while (read(mice[i].fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                int wheel_delta = 0;
#ifdef REL_WHEEL_HI_RES
                if (mice[i].high_resolution &&
                    ev.type == EV_REL && ev.code == REL_WHEEL_HI_RES) {
                    mice[i].wheel_remainder += ev.value;
                    wheel_delta = mice[i].wheel_remainder / 120;
                    mice[i].wheel_remainder %= 120;
                } else
#endif
                if (!mice[i].high_resolution &&
                    ev.type == EV_REL && ev.code == REL_WHEEL) {
                    wheel_delta = ev.value;
                }

                if (wheel_delta != 0) {
                    int step = maximum / BRIGHTNESS_STEP_DIVISOR;
                    if (step < 1) step = 1;
                    brightness += wheel_delta * step;
                    if (brightness < 0) brightness = 0;
                    if (brightness > maximum) brightness = maximum;
                    brightness_write(brightness, maximum);
                }
            }
        }
    }

    for (int i = 0; i < count; ++i) close(mice[i].fd);
    _exit(EXIT_SUCCESS);
}

static void start_brightness_mouse_worker(void) {
    int maximum = brightness_read_max();
    if (maximum > 0) brightness_write(maximum / 2, maximum);

    pid_t child = fork();
    if (child == 0) brightness_mouse_worker();
}
#endif /* !PIBRICK_TUI_NATIVE */


static int read_key(void) {
    unsigned char c;
    ssize_t n = read(STDIN_FILENO, &c, 1);
    if (n != 1) return -1;
    if (c == 27) {
        struct pollfd pfd = {STDIN_FILENO, POLLIN, 0};
        unsigned char first, second;
        if (poll(&pfd, 1, ESC_TIMEOUT_MS) <= 0) return 27;
        if (read(STDIN_FILENO, &first, 1) != 1) return 27;
        if (first == 'O') {
            if (poll(&pfd, 1, ESC_TIMEOUT_MS) <= 0) return -1;
            if (read(STDIN_FILENO, &second, 1) != 1) return -1;
            return -1;
        }
        if (first != '[') return 27;
        if (read(STDIN_FILENO, &second, 1) != 1) return -1;
        if (second == 'A') return 1001;
        if (second == 'B') return 1002;
        if (second == '1') {
            unsigned char terminator;
            if (poll(&pfd, 1, ESC_TIMEOUT_MS) > 0 &&
                read(STDIN_FILENO, &terminator, 1) == 1) {
                if (terminator == '~') return -1;
                if (terminator == '1' && poll(&pfd, 1, ESC_TIMEOUT_MS) > 0 &&
                    read(STDIN_FILENO, &terminator, 1) == 1 && terminator == '~')
                    return -1;
            }
        }
        return -1;
    }
    if (c == '\n' || c == '\r') return 13;
    return c;
}
