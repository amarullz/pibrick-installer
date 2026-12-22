#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/input-event-codes.h>
#include <linux/fs.h>
#include <mntent.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/sysmacros.h>
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/reboot.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

/* Actions invoked by the application workflow in libs/app.c. */
static void perform_system_action(int poweroff);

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

/* Run an interactive shell as a child process. Restore the user's terminal
 * before launching it, then re-enter the TUI terminal mode when it exits. */
#ifndef PIBRICK_TUI_NATIVE
static int ssh_run_command(char *const argv[], int input_fd) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (input_fd >= 0) {
            (void)dup2(input_fd, STDIN_FILENO);
            close(input_fd);
        }
        execvp(argv[0], argv);
        _exit(127);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static int ssh_set_root_password(void) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return -1;

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }
    if (pid == 0) {
        close(pipefd[1]);
        (void)dup2(pipefd[0], STDIN_FILENO);
        close(pipefd[0]);
        execlp("chpasswd", "chpasswd", (char *)NULL);
        _exit(127);
    }

    close(pipefd[0]);
    const char credentials[] = "root:pibrick\n";
    ssize_t written = write(pipefd[1], credentials, sizeof(credentials) - 1);
    close(pipefd[1]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        return -1;
    }
    return written == (ssize_t)(sizeof(credentials) - 1) &&
           WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}

static int ssh_start_server(void) {
    (void)mkdir("/etc/ssh", 0755);
    (void)mkdir("/var/empty", 0755);

    char *keygen_argv[] = {"ssh-keygen", "-A", NULL};
    if (ssh_run_command(keygen_argv, -1) != 0) return -1;

    FILE *config = fopen("/run/pibrick-sshd_config", "w");
    if (!config) return -1;
    fputs("Port 22\n"
          "ListenAddress 0.0.0.0\n"
          "HostKey /etc/ssh/ssh_host_ed25519_key\n"
          "PermitRootLogin yes\n"
          "PasswordAuthentication yes\n"
          "KbdInteractiveAuthentication no\n"
          "PubkeyAuthentication yes\n"
          "StrictModes no\n"
          "PidFile /run/sshd.pid\n", config);
    int config_ok = fclose(config) == 0;
    if (!config_ok) return -1;

    if (ssh_set_root_password() != 0) return -1;

    char *test_argv[] = {"sshd", "-t", "-f", "/run/pibrick-sshd_config", NULL};
    if (ssh_run_command(test_argv, -1) != 0) return -1;

    char *start_argv[] = {"sshd", "-f", "/run/pibrick-sshd_config", NULL};
    return ssh_run_command(start_argv, -1);
}

static void ssh_get_wifi_ip(char *address, size_t size) {
    if (!address || size == 0) return;
    address[0] = '\0';

    struct ifaddrs *interfaces = NULL;
    if (getifaddrs(&interfaces) != 0) return;

    for (struct ifaddrs *it = interfaces; it; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET) continue;
        if (wifi_interface[0] && strcmp(it->ifa_name, wifi_interface) != 0) continue;
        if (it->ifa_flags & IFF_LOOPBACK) continue;

        struct sockaddr_in *addr = (struct sockaddr_in *)it->ifa_addr;
        if (inet_ntop(AF_INET, &addr->sin_addr, address, (socklen_t)size)) break;
    }
    freeifaddrs(interfaces);
}
#endif

static void launch_terminal_child(void) {
    pid_t child;
    int status = 0;
#ifndef PIBRICK_TUI_NATIVE
    char ssh_ip[INET_ADDRSTRLEN] = "";
#endif

    fflush(stdout);
    restore_terminal();

    /* Start SSH only after the user explicitly accepts the confirmation. */
#ifndef PIBRICK_TUI_NATIVE
    int ssh_started = 0;
    if (ssh_enable_requested) {
        if (ssh_start_server() == 0) {
            ssh_started = 1;
            ssh_get_wifi_ip(ssh_ip, sizeof(ssh_ip));
        }
    }
#endif

    /* Start the shell on a clean console and show connection details first. */
    printf("\033[2J\033[H");
    printf("\033[1;36mpiBrick Installer Command Terminal\033[0m\n");
#ifndef PIBRICK_TUI_NATIVE
    if (ssh_started) {
        printf("\033[1;32mSSH Server: Enabled\033[0m\n");
        if (ssh_ip[0]) {
            printf("Address : %s\n", ssh_ip);
            printf("Port    : 22\n");
            printf("Username: root\n");
            printf("Password: pibrick\n");
            printf("\nConnect using: \033[1;36mssh root@%s\033[0m\n", ssh_ip);
        } else {
            printf("\033[1;33mSSH is running, but the Wi-Fi IP address could not be detected.\033[0m\n");
        }
    } else if (ssh_enable_requested) {
        printf("\033[1;31mUnable to start the SSH server.\033[0m\n");
    }
#endif
    printf("\033[90mType 'exit' and press Enter to return to the installer.\033[0m\n\n");
    fflush(stdout);
#ifndef PIBRICK_TUI_NATIVE
    ssh_enable_requested = 0;
#endif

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
                    /* Wi-Fi is now connected. Ask for SSH permission before
                     * opening the shell, just as we do when Wi-Fi was already
                     * connected before the user selected Open Terminal. */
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
            if (page == PAGE_SSID) {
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

        if (page != old_page) {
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
