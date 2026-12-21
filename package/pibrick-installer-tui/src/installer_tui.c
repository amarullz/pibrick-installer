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

/* Application state and workflow. */
#include "libs/app.c"

/* Single translation unit: libraries are included, not compiled separately. */
#include "libs/terminal.c"
#include "libs/ui.c"
#include "libs/input.c"
#include "libs/release.c"

int main(void) {
    (void)setlocale(LC_ALL, "");
    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);
    configure_terminal();
    atexit(restore_terminal);
#ifndef PIBRICK_TUI_DISABLE_MOUSE
    find_mouse();
    if (mouse_fd < 0) fprintf(stderr, "No relative mouse found in /dev/input; keyboard navigation remains available.\n");
#endif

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
#ifndef PIBRICK_TUI_DISABLE_MOUSE
        if (mouse_fd >= 0) {
            fds[1].fd = mouse_fd;
            fds[1].events = POLLIN;
            count = 2;
        }
#endif

        int result = poll(fds, count, 100);
        if (result > 0 && (fds[0].revents & POLLIN)) {
            int key = read_key();
#ifndef PIBRICK_TUI_DISABLE_MOUSE
            /* A keyboard action starts a fresh mouse gesture. */
            mouse_delta_y = 0;
            mouse_ignore_until = now_ms() + MOUSE_DEBOUNCE_MS;
#endif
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
            else if (key == 27 || key == 8 || key == 127) back_page();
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

#ifndef PIBRICK_TUI_DISABLE_MOUSE
        if (count == 2 && (fds[1].revents & POLLIN)) {
            handle_mouse_events();
        }
#endif

        if (result == 0) {
            if (page == PAGE_CONNECTING && ++demo_tick > 8) {
                open_release_page();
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
