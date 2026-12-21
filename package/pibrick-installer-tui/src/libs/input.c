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

#endif /* !PIBRICK_TUI_DISABLE_MOUSE */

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

