#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/input-event-codes.h>
#include <linux/fs.h>
#include <mntent.h>
#include <sys/sysmacros.h>
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

/* Actions invoked by the application workflow in libs/app.c. */
static void perform_system_action(int poweroff);
static int ssh_activation_requested;
#ifndef PIBRICK_TUI_NATIVE
static int ssh_server_active;
static char ssh_server_ip[64];
static char ssh_server_error[192];
#endif

/* Application state and workflow. */
#include "libs/app.c"

/* Single translation unit: libraries are included, not compiled separately. */
#include "libs/terminal.c"
#include "libs/wifi.c"
#include "libs/ui.c"
#include "libs/input.c"
#include "libs/release.c"
#include "libs/download.c"
#include "libs/flash.c"

#ifndef PIBRICK_TUI_NATIVE
static int ssh_run_command(char *const argv[]) {
    pid_t pid = fork();
    int status = 0;
    if (pid < 0) return -1;
    if (pid == 0) {
        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) {
            (void)dup2(nullfd, STDOUT_FILENO);
            (void)dup2(nullfd, STDERR_FILENO);
            if (nullfd > STDERR_FILENO) close(nullfd);
        }
        execv(argv[0], argv);
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        return -1;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}

static int ssh_write_config(void) {
    FILE *file;
    static const char *keys[] = {
        "/etc/ssh/ssh_host_ed25519_key",
        "/etc/ssh/ssh_host_ecdsa_key",
        "/etc/ssh/ssh_host_rsa_key",
        "/etc/ssh/ssh_host_mldsa44_ed25519_key"
    };

    file = fopen("/run/pibrick-sshd_config", "w");
    if (!file) return -1;
    fprintf(file,
        "Port 22\n"
        "AddressFamily any\n"
        "ListenAddress 0.0.0.0\n"
        "ListenAddress ::\n"
        "PidFile /var/run/sshd.pid\n"
        "PermitRootLogin yes\n"
        "PasswordAuthentication yes\n"
        "KbdInteractiveAuthentication no\n"
        "UsePAM no\n"
        "PermitEmptyPasswords no\n"
        "PubkeyAuthentication yes\n"
        "StrictModes no\n"
        "UseDNS no\n"
        "X11Forwarding no\n"
        "PrintMotd yes\n");
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        if (access(keys[i], R_OK) == 0)
            fprintf(file, "HostKey %s\n", keys[i]);
    }
    if (access("/usr/libexec/sftp-server", X_OK) == 0)
        fprintf(file, "Subsystem sftp /usr/libexec/sftp-server\n");
    if (fclose(file) != 0) return -1;
    return 0;
}

static int ssh_port_is_listening(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in address;
    int result;
    if (fd < 0) return 0;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(22);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    result = connect(fd, (struct sockaddr *)&address, sizeof(address));
    close(fd);
    return result == 0;
}

static int ssh_activate_server(void) {
    // char *keygen[] = {"/usr/bin/ssh-keygen", "-A", NULL};
    char *test[] = {"/usr/sbin/sshd", "-t", "-f", "/run/pibrick-sshd_config", NULL};
    char *start[] = {"/usr/sbin/sshd", "-f", "/run/pibrick-sshd_config", NULL};

    if (ssh_port_is_listening()) return 0;

    if (access("/usr/sbin/sshd", X_OK) != 0) {
        snprintf(ssh_server_error, sizeof(ssh_server_error),
                 "OpenSSH server is not installed");
        return -1;
    }
    // if (ssh_run_command(keygen) != 0) {
    //     snprintf(ssh_server_error, sizeof(ssh_server_error),
    //              "Unable to generate SSH host keys");
    //     return -1;
    // }
    if (ssh_write_config() != 0 || ssh_run_command(test) != 0) {
        snprintf(ssh_server_error, sizeof(ssh_server_error),
                 "Unable to create or validate SSH configuration");
        return -1;
    }

    /* S50sshd is disabled in the piBrick image. Do not stop an existing
     * daemon; if port 22 is already occupied, reuse it instead. */
    if (!ssh_port_is_listening() && ssh_run_command(start) != 0) {
        snprintf(ssh_server_error, sizeof(ssh_server_error),
                 "Unable to start SSH server");
        return -1;
    }
    for (int i = 0; i < 30; ++i) {
        if (ssh_port_is_listening()) return 0;
        usleep(100000);
    }
    snprintf(ssh_server_error, sizeof(ssh_server_error),
             "SSH server did not start listening on port 22");
    return -1;
}
#endif

/* Run an interactive shell as a child process. Restore the user's terminal
 * before launching it, then re-enter the TUI terminal mode when it exits. */
static void launch_terminal_child(void) {
    pid_t child;
    int status = 0;

#ifndef PIBRICK_TUI_NATIVE
    if (ssh_activation_requested && !ssh_server_active) {
        ssh_server_error[0] = '\0';
        if (ssh_activate_server() == 0) {
            ssh_server_active = 1;
        }
    }
    if (ssh_server_active) {
        ssh_server_ip[0] = '\0';
        if (wifi_get_ipv4_address(ssh_server_ip, sizeof(ssh_server_ip)) != 0) {
            snprintf(ssh_server_error, sizeof(ssh_server_error),
                     "SSH is enabled, but the Wi-Fi IPv4 address is unavailable");
        }
    }
#endif
    ssh_activation_requested = 0;

    fflush(stdout);
    restore_terminal();

    /* Start the shell on a clean console with SSH details before the prompt. */
    printf("\033[2J\033[H");
    printf("\033[1;36mpiBrick Installer Command Terminal\033[0m\n");
#ifndef PIBRICK_TUI_NATIVE
    if (ssh_server_active && ssh_server_ip[0]) {
        printf("\033[1;32mSSH Server: Enabled\033[0m\n");
        printf("Address : %s\nPort    : 22\nUsername: root\nPassword: pibrick\n\n", ssh_server_ip);
        printf("Connect from another device: ");
        printf("\033[1;36mssh root@%s\033[0m\n\n", ssh_server_ip);
    } else if (ssh_server_error[0]) {
        printf("\033[1;31mSSH Server: %s\033[0m\n\n", ssh_server_error);
    }
#endif
    printf("\033[90mType 'exit' and press Enter to return to the installer.\033[0m\n\n");
    fflush(stdout);

    child = fork();
    if (child == 0) {
        /* Do not inherit the installer's signal handlers in the shell. */
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);
        execlp("bash", "bash", "-i", (char *)NULL);
        perror("Unable to start bash");
        _exit(127);
    }

    if (child < 0) {
        perror("fork");
    } else {
        while (waitpid(child, &status, 0) < 0) {
            if (errno == EINTR) continue;
            perror("waitpid");
            break;
        }
    }

    configure_terminal();
#ifndef PIBRICK_TUI_DISABLE_MOUSE
    find_mouse();
#endif
    draw_screen();
}

/* Perform the requested system action only after leaving raw TUI mode. */
static void perform_system_action(int poweroff) {
    const char *action = poweroff ? "power off" : "reboot";

    fflush(stdout);
    restore_terminal();

    /* Apply the requested boot order immediately before rebooting. If NVMe
     * disappeared during the countdown, leave the current boot order alone. */
    if (!poweroff && pending_boot_order != 0) {
        uint32_t requested_order = pending_boot_order;
        pending_boot_order = 0;
        if (installer_device_exists(PIBRICK_NVME_DEVICE_PATH) &&
            set_boot_order(requested_order) != 0) {
            fprintf(stderr, "\nUnable to set boot order: %s\n",
                    boot_order_error[0] ? boot_order_error : "unknown mailbox error");
            fprintf(stderr, "Press Enter to return to piBrick Installer...");
            fflush(stderr);
            (void)getchar();

            page = system_action_return_page;
            system_action_started_ms = 0;
            system_action_seconds_left = 0;
            progress_value = 0;
            configure_terminal();
#ifndef PIBRICK_TUI_DISABLE_MOUSE
            find_mouse();
#endif
            draw_screen();
            return;
        }
    }

    sync();

    if (reboot(poweroff ? RB_POWER_OFF : RB_AUTOBOOT) == 0) {
        _exit(EXIT_SUCCESS);
    }

    fprintf(stderr, "\nUnable to %s: %s\n", action, strerror(errno));
    fprintf(stderr, "Press Enter to return to piBrick Installer...");
    fflush(stderr);
    (void)getchar();

    page = system_action_return_page;
    system_action_started_ms = 0;
    system_action_seconds_left = 0;
    progress_value = 0;
    configure_terminal();
#ifndef PIBRICK_TUI_DISABLE_MOUSE
    find_mouse();
#endif
    draw_screen();
}

int main(void) {
    (void)setlocale(LC_ALL, "");
    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);
    configure_terminal();
    atexit(restore_terminal);
    atexit(download_cleanup_temp);
#ifndef PIBRICK_TUI_DISABLE_MOUSE
    find_mouse();
    if (mouse_fd < 0) fprintf(stderr, "No relative mouse found in /dev/input; keyboard navigation remains available.\n");
#endif
#ifndef PIBRICK_TUI_NATIVE
    start_brightness_mouse_worker();
#endif

    refresh_welcome_menu();
    draw_screen();

    while (running) {
#ifndef PIBRICK_TUI_NATIVE
        if (page == PAGE_CONNECTING && !wifi_connection_attempted) {
            wifi_connection_attempted = 1;
            ui_loading_message = "Authenticating and requesting an IP address...";
            ui_loading = 1;
            draw_screen();
            int wifi_result = wifi_connect_network();
            ui_loading = 0;
            if (wifi_result == 0) {
                if (terminal_after_wifi) {
                    terminal_after_wifi = 0;
                    menus[PAGE_SSH_PROMPT].selected = 0;
                    page = PAGE_SSH_PROMPT;
                    draw_screen();
                } else {
                    open_release_page();
                }
            } else {
                menus[PAGE_WIFI].subtitle = wifi_last_error();
                page = PAGE_WIFI;
                draw_screen();
            }
        }
#endif
        /* Download synchronously after the download page has been painted.
         * The downloader updates the progress UI while curl is running. */
        if (page == PAGE_FLASH && !flash_attempted) {
            flash_attempted = 1;
            flash_failed = 0;
            progress_value = 0;
            menus[PAGE_FLASH].subtitle = "Writing the image. Do not power off your device.";
            draw_screen();

            int flash_result = flash_selected_image();
            if (flash_result == 0) {
                flash_failed = 0;
                verify_attempted = 0;
                verify_failed = 0;
                progress_value = 0;
                progress_current_bytes = 0;
                progress_total_bytes = 0;
                progress_speed_bytes_sec = 0.0;
                menus[PAGE_VERIFY].subtitle = "Comparing the written data with the original image...";
                page = PAGE_VERIFY;
            } else {
                flash_failed = 1;
                if (flash_error[0]) {
                    char error_message[sizeof(flash_error)];
                    snprintf(error_message, sizeof(error_message), "%s", flash_error);
                    snprintf(flash_error, sizeof(flash_error), "%.105s - Enter to retry", error_message);
                    menus[PAGE_FLASH].subtitle = flash_error;
                } else {
                    menus[PAGE_FLASH].subtitle = "Writing failed. Enter to retry.";
                }
            }
            draw_screen();
        }

        if (page == PAGE_VERIFY && !verify_attempted) {
            verify_attempted = 1;
            verify_failed = 0;
            progress_value = 0;
            menus[PAGE_VERIFY].subtitle = "Reading back the target and comparing image data...";
            draw_screen();

            int verify_result = flash_verify_selected_image();
            if (verify_result == 0) {
                verify_failed = 0;
                progress_value = 100;
                menus[PAGE_SUCCESS].subtitle = "Image written and readback verified successfully";
                page = PAGE_SUCCESS;
            } else {
                verify_failed = 1;
                if (flash_error[0]) {
                    char error_message[sizeof(flash_error)];
                    snprintf(error_message, sizeof(error_message), "%s", flash_error);
                    snprintf(flash_error, sizeof(flash_error),
                             "%.105s - Enter to retry verification", error_message);
                    menus[PAGE_VERIFY].subtitle = flash_error;
                } else {
                    menus[PAGE_VERIFY].subtitle = "Readback verification failed. Enter to retry.";
                }
            }
            draw_screen();
        }

        if (page == PAGE_DOWNLOAD && !download_attempted) {
            download_attempted = 1;
            progress_value = 0;
            menus[PAGE_DOWNLOAD].subtitle = "Downloading... Press C to stop.";
            draw_screen();

            int download_result = download_selected_image();
            if (download_result == 0) {
                download_failed = 0;
                progress_value = 0;
                page = PAGE_FLASH;
            } else if (download_result == -2) {
                download_failed = 0;
                download_attempted = 0;
                progress_value = 0;
                page = PAGE_CONFIRM;
            } else {
                download_failed = 1;
                progress_value = 0;
                if (download_error[0]) {
                    char error_message[sizeof(download_error)];
                    snprintf(error_message, sizeof(error_message), "%s", download_error);
                    snprintf(download_error, sizeof(download_error),
                             "%.105s - Enter to retry", error_message);
                    menus[PAGE_DOWNLOAD].subtitle = download_error;
                } else {
                    menus[PAGE_DOWNLOAD].subtitle = "Download failed. Enter to retry, Backspace to return.";
                }
            }
            draw_screen();
        }

        Page old_page = page;
        int old_selected = menus[page].selected;
        int old_help_open = help_open;
        int old_progress = progress_value;
        int old_system_action_seconds = system_action_seconds_left;
        size_t old_password_len = wifi_password_len;
        size_t old_ssid_len = wifi_ssid_len;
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
            if (key == '\t') {
                help_open = !help_open;
            } else if (help_open) {
                /* Navigation keys dismiss the overlay without activating the
                   underlying page. */
                if (key == 9 || key == 27 || key == 8 || key == 127 ||
                    key == 13 || key == ' ' || key == 1001 || key == 1002)
                    help_open = 0;
            } else if (page == PAGE_SSID) {
                if (key == 27) {
                    back_page();
                } else if (key == 13) {
                    if (wifi_ssid_len > 0) next_page();
                } else if (key == 8 || key == 127) {
                    if (wifi_ssid_len > 0) wifi_ssid_input[--wifi_ssid_len] = '\0';
                } else if (key >= 32 && key <= 126 && wifi_ssid_len < WIFI_SSID_MAX) {
                    wifi_ssid_input[wifi_ssid_len++] = (char)key;
                    wifi_ssid_input[wifi_ssid_len] = '\0';
                }
            } else if (page == PAGE_PASSWORD) {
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
            }
        }

#ifndef PIBRICK_TUI_DISABLE_MOUSE
        if (count == 2 && (fds[1].revents & POLLIN)) {
            handle_mouse_events();
        }
#endif

        /* Update the cancelable reboot/power-off countdown. Input is handled
         * first, so Esc, Backspace, or a right-click can cancel at the deadline. */
        if (page == PAGE_SYSTEM_ACTION) {
            long long elapsed = system_action_now_ms() - system_action_started_ms;
            if (elapsed < 0) elapsed = 0;
            if (elapsed >= SYSTEM_ACTION_DURATION_MS) {
                system_action_seconds_left = 0;
                draw_screen();
                usleep(100000);
                perform_system_action(system_action_poweroff);
            } else {
                long long remaining_ms = SYSTEM_ACTION_DURATION_MS - elapsed;
                system_action_seconds_left = (int)((remaining_ms + 999LL) / 1000LL);
            }
        }

        if (open_terminal_requested) {
            open_terminal_requested = 0;
            launch_terminal_child();
        }

#ifdef PIBRICK_TUI_NATIVE
        if (result == 0) {
            if (page == PAGE_CONNECTING && ++demo_tick > 8) {
                if (terminal_after_wifi) {
                    terminal_after_wifi = 0;
                    page = PAGE_WELCOME;
                    open_terminal_requested = 1;
                } else {
                    open_release_page();
                }
                demo_tick = 0;
            }
        }
#endif

        if (!running) break;

        if (page != old_page || help_open != old_help_open) {
            draw_screen();
        } else if (page == PAGE_PASSWORD && wifi_password_len != old_password_len) {
            if (terminal_size(&rows, &cols) == 0 && rows >= 20 && cols >= 50)
                redraw_password_field(rows, cols);
        } else if (page == PAGE_SSID && wifi_ssid_len != old_ssid_len) {
            if (terminal_size(&rows, &cols) == 0 && rows >= 20 && cols >= 50)
                redraw_ssid_field(rows, cols);
        } else if (menus[page].selected != old_selected) {
            if (terminal_size(&rows, &cols) == 0 && rows >= 20 && cols >= 50) {
                int top = page == PAGE_CONNECTING ? 5 : 4;
                (void)old_selected;
                redraw_menu_items(page, rows, cols, top);
                fflush(stdout);
            }
        } else if (system_action_seconds_left != old_system_action_seconds &&
                   page == PAGE_SYSTEM_ACTION) {
            if (terminal_size(&rows, &cols) == 0 && rows >= 20 && cols >= 50)
                update_system_action_progress(rows, cols);
        } else if (progress_value != old_progress &&
                   (page == PAGE_FLASH || page == PAGE_VERIFY)) {
            if (terminal_size(&rows, &cols) == 0 && rows >= 20 && cols >= 50) {
                draw_progress_update(rows, cols);
            }
        }
    }
    return 0;
}
