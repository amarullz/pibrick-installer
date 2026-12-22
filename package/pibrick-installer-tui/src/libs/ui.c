/* piBrick Installer TUI rendering library.
 * Contains the existing screen layout, menu, password, summary and progress UI.
 * Included by installer_tui.c; do not compile this file separately.
 */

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
    static const char *brand = "piBrick Installer";
    static const char *help_hint = " TAB Info";
    int brand_len = (int)strlen(brand);
    int hint_len = (int)strlen(help_hint);

    /* Never write into the terminal's final column: some consoles wrap as
       soon as that cell is touched, even when the cursor is at the edge. */
    move_to(rows - 1, 1);
    printf("\033[2K\033[90m");
    for (int i = 0; i < cols - 1; ++i) printf("─");

    move_to(rows, 1);
    printf("\033[2K\033[90m%s", help_hint);
    if (cols > brand_len + 2) {
        int brand_col = cols - brand_len - 1;
        if (brand_col > hint_len + 2) {
            move_to(rows, brand_col);
            printf("%s", brand);
        }
    }
    printf("\033[0m");
}

static void draw_help_popup(int rows, int cols) {
    enum { HELP_WIDTH = 58, HELP_HEIGHT = 11 };
    static const struct {
        const char *key;
        const char *description;
    } shortcuts[] = {
        {"Trackpad", "Navigate menu items"},
        {"Back", "Go back to the previous page"},
        {"Enter/Center", "Select the highlighted item"},
        {"Wheel", "Adjust display brightness"}
    };

    /* Keep the popup inside the terminal. Never write to its final column. */
    int width = HELP_WIDTH;
    if (width > cols - 2) width = cols - 2;
    if (width < 20 || rows < HELP_HEIGHT + 2) return;

    int height = HELP_HEIGHT;
    int left = (cols - width) / 2 + 1;
    int top = (rows - height) / 2 + 1;
    int inner = width - 2;
    if (inner < 1) return;

    char line[HELP_WIDTH + 1];
    const char *title = "piBrick Installer Help";
    int title_len = (int)strlen(title);
    if (title_len > inner) title_len = inner;

    /* Unicode box-drawing characters provide a clean border without +-|. */
    move_to(top, left);
    printf("\033[1;36m┌");
    for (int i = 0; i < inner; ++i) printf("─");
    printf("┐\033[0m");

    memset(line, ' ', (size_t)inner);
    memcpy(line + (inner - title_len) / 2, title, (size_t)title_len);
    line[inner] = '\0';
    move_to(top + 1, left);
    printf("\033[1;36m│\033[1;97m%s\033[1;36m│\033[0m", line);

    /* Separator directly below the title. Keep one cell of padding inside
       both vertical borders on every text row. */
    move_to(top + 2, left);
    printf("\033[1;36m├");
    for (int i = 0; i < inner; ++i) printf("─");
    printf("┤\033[0m");

    for (int i = 0; i < 4 && i + 3 < height - 1; ++i) {
        char content[HELP_WIDTH + 1];
        int key_width = 14;
        int desc_width = inner - key_width - 3;
        if (desc_width < 0) desc_width = 0;
        snprintf(content, sizeof(content), " %-*.*s %-*.*s ",
                 key_width, key_width, shortcuts[i].key,
                 desc_width, desc_width, shortcuts[i].description);
        content[inner] = '\0';
        move_to(top + 3 + i, left);
        printf("\033[1;36m│\033[97m%s\033[1;36m│\033[0m", content);
    }

    /* Blank separator followed by the program copyright and license. */
    if (height >= 9) {
        memset(line, ' ', (size_t)inner);
        line[inner] = '\0';
        move_to(top + 7, left);
        printf("\033[1;36m│\033[97m%s\033[1;36m│\033[0m", line);

        const char *about[] = {
            "piBrick Installer (c) 2026 - pibrick.net",
            "Licensed under the GNU General Public License v3.0"
        };
        for (int i = 0; i < 2; ++i) {
            memset(line, ' ', (size_t)inner);
            int text_width = inner - 2;
            if (text_width < 0) text_width = 0;
            snprintf(line, sizeof(line), " %-*.*s ", text_width, text_width, about[i]);
            line[inner] = '\0';
            move_to(top + 8 + i, left);
            printf("\033[1;36m│\033[97m%s\033[1;36m│\033[0m", line);
        }
    }

    move_to(top + height - 1, left);
    printf("\033[1;36m└");
    for (int i = 0; i < inner; ++i) printf("─");
    printf("┘\033[0m");
}

static void draw_menu_item(const Menu *m, int index, int cols, int top) {
    int card_width = cols < 58 ? cols - 4 : 54;
    int card_x = (cols - card_width) / 2 + 1;
    int row_step = page == PAGE_WELCOME ? 1 : page == PAGE_WIFI ? 2 : 3;
    int row = top + (page == PAGE_CONFIRM ? 7 : 5) + index * row_step;

    move_to(row, 1);
    printf("\033[2K");
    move_to(row, card_x);

    if ((page == PAGE_WELCOME || page == PAGE_WIFI) &&
        m->items[index] && strcmp(m->items[index], "------") == 0) {
        printf("\033[90m     ────────────────────\033[0m");
        return;
    }

    if (page == PAGE_WIFI) {
        /* Wi-Fi labels contain their own ANSI colors for the signal bars.
           Keep selection highlighting on the marker so it cannot override
           the signal indicator's green/yellow/red colors. */
        if (index == m->selected)
            printf("\033[38;5;214;1m  >  ");
        else
            printf("     ");
        printf("\033[97m%s\033[0m", m->items[index]);
    } else if (index == m->selected) {
        printf("\033[38;5;214;1m");
        printf("  >  %-*.*s", card_width - 5, card_width - 5, m->items[index]);
        printf("\033[0m");
    } else {
        printf("\033[97m     %.*s\033[0m", card_width - 5, m->items[index]);
    }
}

static void redraw_menu_items(Page p, int rows, int cols, int top) {
    Menu *m = &menus[p];
    int row_step = p == PAGE_WELCOME ? 1 : p == PAGE_WIFI ? 2 : 3;
    int first_row = top + (p == PAGE_CONFIRM ? 7 : 5);
    int last_row = p == PAGE_WIFI ? rows - 2 : rows - 4;

    /* Repaint only the menu rows. Other page content (such as the Ready to
       install summary below the menu) must remain visible while selection moves. */
    for (int i = 0; i < m->count; ++i) {
        int row = first_row + i * row_step;
        if (row >= last_row) break;
        draw_menu_item(m, i, cols, top);
    }
}

static void draw_menu(Page p, int rows, int cols, int top) {
    Menu *m = &menus[p];
    center_text(top, cols, m->title, "\033[1;97m");
    center_text(top + 2, cols, m->subtitle, "\033[36m");

    int row_step = p == PAGE_WELCOME ? 1 : p == PAGE_WIFI ? 2 : 3;
    for (int i = 0; i < m->count; ++i) {
        int row = top + (p == PAGE_CONFIRM ? 7 : 5) + i * row_step;
        if (row >= (p == PAGE_WIFI ? rows - 2 : rows - 4)) break;
        draw_menu_item(m, i, cols, top);
    }
}

static void draw_ssid_page(int rows, int cols) {
    char field[WIFI_SSID_MAX + 8];
    snprintf(field, sizeof(field), "[ %-32s ]", wifi_ssid_input);
    center_text(4, cols, menus[PAGE_SSID].title, "\033[1;97m");
    center_text(6, cols, menus[PAGE_SSID].subtitle, "\033[36m");
    move_to(rows / 2, 1);
    printf("\033[2K");
    center_text(rows / 2, cols, field, "\033[38;5;214;1m");
    center_text(rows / 2 + 2, cols, "Type network name, then press Enter", "\033[90m");
}

static void redraw_ssid_field(int rows, int cols) {
    draw_ssid_page(rows, cols);
    draw_footer(rows, cols);
    if (help_open) draw_help_popup(rows, cols);
    fflush(stdout);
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
    if (help_open) draw_help_popup(rows, cols);
    fflush(stdout);
}

static void draw_summary(int row, int cols) {
    char line[256];
    int left = (cols - 60) / 2 + 1;
    if (left < 2) left = 2;

    const char *labels[] = {"Wi-Fi", "Release", "Edition", "Target"};
    const char *values[] = {wifi_name, release_name, edition_name, NULL};
    for (int i = 0; i < 4; ++i) {
        if (i == 3)
            snprintf(line, sizeof(line), "%s: %s (%s)", labels[i], target_name,
                     target_device_path);
        else
            snprintf(line, sizeof(line), "%s: %s", labels[i], values[i]);
        move_to(row + i, left);
        printf("\033[2K\033[36m%s\033[0m", line);
    }
}

static void draw_target_caution(int cols) {
    /* Keep the warning immediately below the subtitle, centered and visually
       separate from the selection menu and installation summary. */
    center_text(8, cols, "CAUTION: The selected target will be erased.", "\033[33;1m");
    center_text(9, cols, "All existing data will be permanently lost.", "\033[33;1m");
}


static void draw_progress_details(int rows, int cols) {
    char left[64];
    char right[32];
    unsigned long long current_mb = progress_current_bytes / (1024ULL * 1024ULL);
    unsigned long long total_mb = progress_total_bytes / (1024ULL * 1024ULL);
    unsigned long long speed_mb = (unsigned long long)(
        progress_speed_bytes_sec < 0 ? 0 : progress_speed_bytes_sec) /
        (1024ULL * 1024ULL);

    if (progress_total_bytes > 0) {
        snprintf(left, sizeof(left), "%llu / %llu MB", current_mb, total_mb);
    } else {
        snprintf(left, sizeof(left), "%llu / -- MB", current_mb);
    }
    snprintf(right, sizeof(right), "%llu MB/s", speed_mb);

    /* Match the progress bar's exact width and align the two values to its edges. */
    int bar_width = cols < 50 ? cols - 8 : 42;
    int x = (cols - bar_width) / 2 + 1;
    int inner_width = bar_width - 2;
    int right_len = (int)strlen(right);
    int left_width = inner_width - right_len;
    if (left_width < 1) left_width = 1;

    int stats_row = rows / 2 + 5;
    move_to(stats_row, 1);
    printf("\033[2K");
    /* Align the statistics with the usable area inside the progress bar.
       The left value starts at the bar's first cell; speed ends at its last. */
    move_to(stats_row, x + 1);
    printf("%-*s%s", left_width, left, right);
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
    /* Keep the percentage on its own line immediately below the bar. */
    center_text(row + 1, cols, pct, "\033[1;97m");
    draw_progress_details(rows, cols);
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
    /* Redraw the percentage on its own line immediately below the bar. */
    move_to(row + 1, 1);
    printf("\033[2K");
    center_text(row + 1, cols, pct, "\033[1;97m");
    /* Explicitly preserve the blank separator row. */
    move_to(row + 2, 1);
    printf("\033[2K");
    draw_progress_details(rows, cols);
    fflush(stdout);
}

static void draw_system_action_progress(int rows, int cols) {
    char message[96];
    int seconds = system_action_seconds_left;
    const char *verb = system_action_poweroff ? "Powering off" : "Rebooting";
    const char *unit = seconds == 1 ? "second" : "seconds";

    snprintf(message, sizeof(message), "%s in %d %s...", verb, seconds, unit);
    center_text(5, cols, system_action_poweroff ? "Power off" : "Reboot", "\033[1;97m");
    center_text(rows / 2 + 1, cols, message, "\033[1;36m");
    center_text(rows / 2 + 4, cols, "Press Back to cancel", "\033[90m");
}

static void update_system_action_progress(int rows, int cols) {
    char message[96];
    int seconds = system_action_seconds_left;
    const char *verb = system_action_poweroff ? "Powering off" : "Rebooting";
    const char *unit = seconds == 1 ? "second" : "seconds";

    snprintf(message, sizeof(message), "%s in %d %s...", verb, seconds, unit);
    move_to(rows / 2 + 1, 1);
    printf("\033[2K");
    center_text(rows / 2 + 1, cols, message, "\033[1;36m");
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
    if (ui_loading) {
        /* Network operations must never leave stale/selectable menu entries
         * visible. Render a dedicated loading state instead. */
        center_text(5, cols, menus[page].title, "\033[1;97m");
        center_text(7, cols, menus[page].subtitle, "\033[36m");
        center_text(rows / 2, cols, "LOADING...", "\033[38;5;214;1m");
        center_text(rows / 2 + 2, cols, ui_loading_message, "\033[90m");
    } else if (page == PAGE_SYSTEM_ACTION) {
        draw_system_action_progress(rows, cols);
    } else if (page == PAGE_DOWNLOAD || page == PAGE_FLASH || page == PAGE_VERIFY) {
        char download_label[128];
        if (page == PAGE_DOWNLOAD) {
            snprintf(download_label, sizeof(download_label),
                     "Downloading piBrick OS %s image...", edition_name);
        } else {
            snprintf(download_label, sizeof(download_label), "%s",
                     page == PAGE_FLASH ? "Writing image to selected storage..."
                                        : "Reading back and comparing image data...");
        }
        const char *label = download_label;
        center_text(5, cols, menus[page].title, "\033[1;97m");
        center_text(7, cols, menus[page].subtitle, "\033[36m");
        draw_progress(rows, cols, label);
        center_text(rows - 4, cols, "Please keep your device powered on", "\033[90m");
    } else if (page == PAGE_SSID) {
        draw_ssid_page(rows, cols);
    } else if (page == PAGE_PASSWORD) {
        draw_password_page(rows, cols);
    } else if (page == PAGE_CONNECTING) {
        draw_menu(page, rows, cols, 5);
        center_text(rows - 4, cols, "Connecting...", "\033[36m");
    } else {
        draw_menu(page, rows, cols, 4);
        if (page == PAGE_CONFIRM) {
            draw_summary(rows - 8, cols);
            draw_target_caution(cols);
        }
        if (page == PAGE_SUCCESS) center_text(rows - 4, cols, "Your device is ready to use.", "\033[32m");
    }
    draw_footer(rows, cols);
    if (help_open) draw_help_popup(rows, cols);
    fflush(stdout);
}

