/* Terminal lifecycle, terminal dimensions and ANSI cursor primitives.
 * Included by installer_tui.c; do not compile this file separately.
 */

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

