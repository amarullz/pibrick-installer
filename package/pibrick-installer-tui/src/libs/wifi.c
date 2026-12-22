/* Real Wi-Fi support for the Buildroot installer.
 * This file is included by installer_tui.c; do not compile separately.
 * Native development builds intentionally keep the mock Wi-Fi workflow.
 */
#ifndef PIBRICK_TUI_NATIVE

#include <arpa/inet.h>
#include <ctype.h>
#include <time.h>

#define WIFI_MAX_NETWORKS 10
#define WIFI_IFACE_MAX 32
#define WIFI_CTRL_DIR "/run/wpa_supplicant-pibrick"
#define WIFI_CONFIG_FILE "/run/pibrick-installer-wpa.conf"
#define WIFI_PID_FILE "/run/pibrick-installer-wpa.pid"
#define WIFI_DHCP_SCRIPT_FILE "/run/pibrick-installer-udhcpc.script"
#define WIFI_DHCP_LEASE_FILE "/run/pibrick-installer-udhcpc.lease"

typedef struct {
    char ssid[WIFI_SSID_MAX + 1];
    WifiSecurity security;
    int signal_dbm;
    int has_2ghz;
    int has_5ghz;
} WifiNetwork;

static WifiNetwork wifi_networks[WIFI_MAX_NETWORKS];
static int wifi_network_count;
static char wifi_interface[WIFI_IFACE_MAX];
static char wifi_selected_ssid[WIFI_SSID_MAX + 1];
static char wifi_connected_ssid[WIFI_SSID_MAX + 1];
static char wifi_error[160];

/* Successful credentials are kept only in RAM for this installer session.
 * This lets the user revisit Wi-Fi settings without re-entering a password,
 * while avoiding persistent storage of network secrets in the initramfs. */
#define WIFI_CREDENTIAL_CACHE_MAX 16
typedef struct {
    char ssid[WIFI_SSID_MAX + 1];
    char password[WIFI_PASSWORD_MAX + 1];
} WifiCredential;
static WifiCredential wifi_credentials[WIFI_CREDENTIAL_CACHE_MAX];
static size_t wifi_credential_count;
static size_t wifi_credential_next;

static void wifi_restore_selected_password(void) {
    const char *ssid = wifi_selected_ssid;
    memset(wifi_password, 0, sizeof(wifi_password));
    wifi_password_len = 0;

    if (!ssid || !*ssid || wifi_selected_security == WIFI_SECURITY_OPEN)
        return;

    for (size_t i = 0; i < wifi_credential_count; ++i) {
        if (strcmp(wifi_credentials[i].ssid, ssid) == 0) {
            snprintf(wifi_password, sizeof(wifi_password), "%s",
                     wifi_credentials[i].password);
            wifi_password_len = strlen(wifi_password);
            return;
        }
    }
}

static void wifi_remember_password(const char *ssid, const char *password) {
    if (!ssid || !*ssid || !password || !*password) return;

    size_t slot = wifi_credential_count;
    for (size_t i = 0; i < wifi_credential_count; ++i) {
        if (strcmp(wifi_credentials[i].ssid, ssid) == 0) {
            slot = i;
            break;
        }
    }

    if (slot == wifi_credential_count) {
        if (wifi_credential_count < WIFI_CREDENTIAL_CACHE_MAX) {
            ++wifi_credential_count;
        } else {
            slot = wifi_credential_next;
            wifi_credential_next = (wifi_credential_next + 1) % WIFI_CREDENTIAL_CACHE_MAX;
        }
    }

    memset(&wifi_credentials[slot], 0, sizeof(wifi_credentials[slot]));
    snprintf(wifi_credentials[slot].ssid, sizeof(wifi_credentials[slot].ssid), "%s", ssid);
    snprintf(wifi_credentials[slot].password, sizeof(wifi_credentials[slot].password), "%s", password);
}

static long long wifi_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static int wifi_wait_child(pid_t pid, int timeout_ms, int *status_out) {
    long long deadline = wifi_now_ms() + timeout_ms;
    int status = 0;
    for (;;) {
        pid_t result = waitpid(pid, &status, WNOHANG);
        if (result == pid) {
            if (status_out) *status_out = status;
            return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
        }
        if (result < 0 && errno != EINTR) return -1;
        if (wifi_now_ms() >= deadline) {
            kill(pid, SIGTERM);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            if (status_out) *status_out = status;
            return -2;
        }
        struct timespec pause = {0, 100000000L};
        nanosleep(&pause, NULL);
    }
}

static int wifi_exec(char *const argv[], int timeout_ms) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int nullfd = open("/dev/null", O_RDWR);
        if (nullfd >= 0) {
            dup2(nullfd, STDOUT_FILENO);
            dup2(nullfd, STDERR_FILENO);
            if (nullfd > STDERR_FILENO) close(nullfd);
        }
        execvp(argv[0], argv);
        dprintf(STDERR_FILENO, "Unable to execute %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    return wifi_wait_child(pid, timeout_ms, NULL);
}

/* Disable 802.11 power saving for the installer session. Large image downloads
 * are throughput-sensitive, and the minimal Buildroot image should not leave
 * the adapter in its power-saving default state. */
static void wifi_disable_power_save(void) {
    char *argv[] = {"iw", "dev", wifi_interface, "set", "power_save", "off", NULL};
    (void)wifi_exec(argv, 3000);
}

static int wifi_capture(char *const argv[], char *output, size_t output_size,
                        int timeout_ms) {
    int pipefd[2];
    if (!output || output_size < 2 || pipe(pipefd) != 0) return -1;
    output[0] = '\0';

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        execvp(argv[0], argv);
        dprintf(STDERR_FILENO, "Unable to execute %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }

    close(pipefd[1]);
    int flags = fcntl(pipefd[0], F_GETFL, 0);
    if (flags >= 0) fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);

    size_t used = 0;
    int status = 0;
    int child_done = 0;
    long long deadline = wifi_now_ms() + timeout_ms;
    while (wifi_now_ms() < deadline) {
        struct pollfd pfd = {pipefd[0], POLLIN | POLLHUP, 0};
        (void)poll(&pfd, 1, 100);
        if (pfd.revents & (POLLIN | POLLHUP)) {
            char buffer[512];
            ssize_t n;
            while ((n = read(pipefd[0], buffer, sizeof(buffer))) > 0) {
                size_t copy = (size_t)n;
                if (copy > output_size - used - 1) copy = output_size - used - 1;
                if (copy > 0) {
                    memcpy(output + used, buffer, copy);
                    used += copy;
                    output[used] = '\0';
                }
            }
        }
        if (!child_done) {
            pid_t w = waitpid(pid, &status, WNOHANG);
            if (w == pid) child_done = 1;
            else if (w < 0 && errno != EINTR) break;
        }
        if (child_done && !(pfd.revents & POLLIN)) break;
    }
    if (!child_done) {
        kill(pid, SIGTERM);
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        close(pipefd[0]);
        return -2;
    }

    /* Drain any bytes buffered after the child exited. */
    for (;;) {
        char buffer[256];
        ssize_t n = read(pipefd[0], buffer, sizeof(buffer));
        if (n <= 0) break;
        size_t copy = (size_t)n;
        if (copy > output_size - used - 1) copy = output_size - used - 1;
        if (copy > 0) {
            memcpy(output + used, buffer, copy);
            used += copy;
            output[used] = '\0';
        }
    }
    close(pipefd[0]);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}

static int wifi_set_interface_name(const char *name) {
    if (!name || !*name || strlen(name) >= sizeof(wifi_interface)) return -1;
    /* Only accept an interface that currently exists in sysfs. */
    char path[512];
    struct stat st;
    snprintf(path, sizeof(path), "/sys/class/net/%s", name);
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
    snprintf(wifi_interface, sizeof(wifi_interface), "%s", name);
    return 0;
}

static int wifi_find_interface(void) {
    DIR *dir;
    struct dirent *entry;
    wifi_interface[0] = '\0';

    /* Prefer nl80211's view of wireless interfaces. This catches interfaces
     * that are not exposed through the legacy per-interface sysfs markers. */
    char output[4096];
    char *iw_argv[] = {"iw", "dev", NULL};
    if (wifi_capture(iw_argv, output, sizeof(output), 3000) == 0) {
        char *line = output;
        while (*line) {
            char *next = strchr(line, '\n');
            if (next) *next = '\0';
            while (*line == ' ' || *line == '\t') ++line;
            if (strncmp(line, "Interface ", 10) == 0 &&
                wifi_set_interface_name(line + 10) == 0) return 0;
            if (!next) break;
            line = next + 1;
        }
    }

    /* Fallback for systems that do not include iw. */
    dir = opendir("/sys/class/net");
    if (!dir) {
        snprintf(wifi_error, sizeof(wifi_error), "Unable to inspect network interfaces");
        return -1;
    }
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        char path[512];
        struct stat st;
        if (strlen(entry->d_name) >= sizeof(wifi_interface)) continue;
        snprintf(path, sizeof(path), "/sys/class/net/%s/wireless", entry->d_name);
        if (stat(path, &st) == 0) {
            snprintf(wifi_interface, sizeof(wifi_interface), "%s", entry->d_name);
            break;
        }
        snprintf(path, sizeof(path), "/sys/class/net/%s/phy80211", entry->d_name);
        if (stat(path, &st) == 0) {
            snprintf(wifi_interface, sizeof(wifi_interface), "%s", entry->d_name);
            break;
        }
    }
    closedir(dir);

    /* Last sysfs fallback: enumerate each PHY device net directory. This is
     * useful on drivers whose per-interface wireless marker is not populated. */
    if (!wifi_interface[0]) {
        DIR *phys = opendir("/sys/class/ieee80211");
        if (phys) {
            while ((entry = readdir(phys)) != NULL && !wifi_interface[0]) {
                if (entry->d_name[0] == '.') continue;
                char path[512];
                snprintf(path, sizeof(path), "/sys/class/ieee80211/%s/device/net", entry->d_name);
                DIR *nets = opendir(path);
                if (!nets) continue;
                struct dirent *net;
                while ((net = readdir(nets)) != NULL) {
                    if (net->d_name[0] == '.') continue;
                    if (wifi_set_interface_name(net->d_name) == 0) break;
                }
                closedir(nets);
            }
            closedir(phys);
        }
    }

    if (!wifi_interface[0]) {
        snprintf(wifi_error, sizeof(wifi_error),
                 "No Wi-Fi interface found; check kernel driver and firmware");
        return -1;
    }
    return 0;
}

static int wifi_write_config(const char *ssid, const char *password,
                             WifiSecurity security) {
    FILE *file = fopen(WIFI_CONFIG_FILE, "w");
    if (!file) {
        snprintf(wifi_error, sizeof(wifi_error), "Cannot create Wi-Fi configuration");
        return -1;
    }
    (void)fchmod(fileno(file), 0600);
    fprintf(file, "ctrl_interface=%s\nupdate_config=0\nap_scan=1\n", WIFI_CTRL_DIR);
    if (ssid) {
        fprintf(file, "\nnetwork={\n    ssid=\"");
        for (const unsigned char *p = (const unsigned char *)ssid; *p; ++p) {
            if (*p == '\\' || *p == '"') fputc('\\', file);
            if (*p >= 32 && *p != 127) fputc(*p, file);
        }
        fprintf(file, "\"\n");
        if (security == WIFI_SECURITY_OPEN) {
            fprintf(file, "    key_mgmt=NONE\n");
        } else {
            const char *key_mgmt = security == WIFI_SECURITY_SAE_ONLY ? "SAE" :
                                   security == WIFI_SECURITY_SAE ? "WPA-PSK SAE" : "WPA-PSK";
            fprintf(file, "    key_mgmt=%s\n", key_mgmt);
            if (security == WIFI_SECURITY_SAE) fprintf(file, "    ieee80211w=1\n");
            if (security == WIFI_SECURITY_SAE_ONLY) fprintf(file, "    ieee80211w=2\n");
            if (security != WIFI_SECURITY_SAE_ONLY) {
                fprintf(file, "    psk=\"");
                for (const unsigned char *p = (const unsigned char *)password; *p; ++p) {
                    if (*p == '\\' || *p == '"') fputc('\\', file);
                    if (*p >= 32 && *p != 127) fputc(*p, file);
                }
                fprintf(file, "\"\n");
            }
            if (security == WIFI_SECURITY_SAE || security == WIFI_SECURITY_SAE_ONLY) {
                fprintf(file, "    sae_password=\"");
                for (const unsigned char *p = (const unsigned char *)password; *p; ++p) {
                    if (*p == '\\' || *p == '"') fputc('\\', file);
                    if (*p >= 32 && *p != 127) fputc(*p, file);
                }
                fprintf(file, "\"\n");
            }
        }
        fprintf(file, "}\n");
    }
    int failed = ferror(file);
    if (fclose(file) != 0) failed = 1;
    if (failed) {
        unlink(WIFI_CONFIG_FILE);
        snprintf(wifi_error, sizeof(wifi_error), "Unable to write Wi-Fi configuration");
        return -1;
    }
    return 0;
}

static int wifi_pid_is_supplicant(long pid_value) {
    char path[64];
    char command[512];
    if (pid_value <= 1) return 0;
    snprintf(path, sizeof(path), "/proc/%ld/cmdline", pid_value);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t n = read(fd, command, sizeof(command) - 1);
    close(fd);
    if (n <= 0) return 0;
    command[n] = '\0';
    return strstr(command, "wpa_supplicant") != NULL;
}

static void wifi_stop_owned_supplicant(void) {
    FILE *file = fopen(WIFI_PID_FILE, "r");
    if (file) {
        long pid_value = 0;
        if (fscanf(file, "%ld", &pid_value) == 1 && pid_value > 1 &&
            pid_value != getpid() && wifi_pid_is_supplicant(pid_value)) {
            kill((pid_t)pid_value, SIGTERM);
            for (int i = 0; i < 20 && kill((pid_t)pid_value, 0) == 0; ++i) {
                struct timespec pause = {0, 100000000L};
                nanosleep(&pause, NULL);
            }
        }
        fclose(file);
    }
    unlink(WIFI_PID_FILE);
}

static int wifi_start_supplicant(void) {
    if (mkdir(WIFI_CTRL_DIR, 0770) != 0 && errno != EEXIST) {
        snprintf(wifi_error, sizeof(wifi_error), "Cannot create Wi-Fi control directory");
        return -1;
    }
    char *argv[] = {"wpa_supplicant", "-B", "-i", wifi_interface,
                    "-c", WIFI_CONFIG_FILE, "-P", WIFI_PID_FILE, NULL};
    if (wifi_exec(argv, 5000) != 0) {
        snprintf(wifi_error, sizeof(wifi_error), "Unable to start wpa_supplicant");
        return -1;
    }

    /* -B returns before the control socket is necessarily ready.  Wait for
     * it explicitly; otherwise the first scan often races daemon startup. */
    long long deadline = wifi_now_ms() + 8000;
    char response[256];
    while (wifi_now_ms() < deadline) {
        char *ping[] = {"wpa_cli", "-p", WIFI_CTRL_DIR, "-i", wifi_interface,
                        "ping", NULL};
        if (wifi_capture(ping, response, sizeof(response), 1500) == 0 &&
            strstr(response, "PONG")) return 0;
        struct timespec pause = {0, 250000000L};
        nanosleep(&pause, NULL);
    }
    snprintf(wifi_error, sizeof(wifi_error), "Wi-Fi control interface did not become ready");
    return -1;
}

static int wifi_ensure_supplicant(void) {
    if (wifi_find_interface() != 0) return -1;

    /* Clear a software rfkill block before bringing the netdev up. A hard
     * rfkill switch cannot be overridden; the subsequent link-up check will
     * fail and the user will receive a useful error. */
    char *rfkill[] = {"rfkill", "unblock", "wifi", NULL};
    (void)wifi_exec(rfkill, 2000); /* rfkill is optional on minimal images. */

    char *up[] = {"ip", "link", "set", "dev", wifi_interface, "up", NULL};
    if (wifi_exec(up, 3000) != 0) {
        snprintf(wifi_error, sizeof(wifi_error),
                 "Cannot bring %s up; check rfkill and Wi-Fi driver", wifi_interface);
        return -1;
    }
    wifi_disable_power_save();

    if (access(WIFI_PID_FILE, R_OK) == 0) {
        FILE *pidfile = fopen(WIFI_PID_FILE, "r");
        long pid_value = 0;
        if (pidfile) {
            int valid = fscanf(pidfile, "%ld", &pid_value) == 1;
            fclose(pidfile);
            if (valid && pid_value > 1 && kill((pid_t)pid_value, 0) == 0 &&
                wifi_pid_is_supplicant(pid_value)) return 0;
        }
        unlink(WIFI_PID_FILE);
    }
    if (wifi_write_config(NULL, NULL, WIFI_SECURITY_OPEN) != 0) return -1;
    return wifi_start_supplicant();
}

static int wifi_cli_capture(const char *command, char *output, size_t size,
                            int timeout_ms) {
    char *argv[] = {"wpa_cli", "-p", WIFI_CTRL_DIR, "-i", wifi_interface,
                    (char *)command, NULL};
    return wifi_capture(argv, output, size, timeout_ms);
}

/* Refresh the SSID currently associated by wpa_supplicant.  This is used
 * both to mark the active network in the list and to make it the default
 * selection when the Wi-Fi manager is opened again. */
static void wifi_update_connected_ssid(void) {
    char status[2048];
    wifi_connected_ssid[0] = '\0';

    if (wifi_cli_capture("status", status, sizeof(status), 2500) != 0 ||
        !strstr(status, "wpa_state=COMPLETED"))
        return;

    char *save = NULL;
    for (char *line = strtok_r(status, "\r\n", &save);
         line; line = strtok_r(NULL, "\r\n", &save)) {
        if (strncmp(line, "ssid=", 5) == 0 && line[5]) {
            snprintf(wifi_connected_ssid, sizeof(wifi_connected_ssid), "%s", line + 5);
        }
    }
}

/* Check whether the Wi-Fi interface already has a usable IPv4 address.
 * This also works when the connection was established outside this TUI. */
static int wifi_get_ipv4_address(char *address, size_t address_size) {
    char output[2048];
    if (!address || address_size == 0) return -1;
    address[0] = '\0';
    if (!wifi_interface[0] && wifi_find_interface() != 0) return -1;
    char *argv[] = {"ip", "-4", "addr", "show", "dev", wifi_interface, NULL};
    if (wifi_capture(argv, output, sizeof(output), 3000) != 0) return -1;

    char *save = NULL;
    for (char *line = strtok_r(output, "\r\n", &save);
         line; line = strtok_r(NULL, "\r\n", &save)) {
        char *inet = strstr(line, "inet ");
        if (!inet) continue;
        inet += 5;
        char *end = strchr(inet, '/');
        if (!end) continue;
        size_t length = (size_t)(end - inet);
        if (length == 0 || length >= address_size) continue;
        memcpy(address, inet, length);
        address[length] = '\0';
        if (strcmp(address, "127.0.0.1") != 0) return 0;
        address[0] = '\0';
    }
    return -1;
}

static int wifi_is_connected(void) {
    char address[64];
    if (!wifi_interface[0] && wifi_find_interface() != 0) return 0;
    wifi_update_connected_ssid();
    if (wifi_connected_ssid[0]) return 1;
    return wifi_get_ipv4_address(address, sizeof(address)) == 0;
}

/* Return true when the selected SSID is already associated and has an IPv4
 * address. Internet ping is deliberately not used here: DNS/ICMP can be slow
 * or blocked even while Wi-Fi is connected, and must not trigger a reconnect. */
static int wifi_selected_network_is_online(void) {
    char status[2048];
    if (!wifi_selected_ssid[0] ||
        wifi_cli_capture("status", status, sizeof(status), 1500) != 0 ||
        !strstr(status, "wpa_state=COMPLETED"))
        return 0;

    int same_ssid = 0;
    char *save = NULL;
    for (char *line = strtok_r(status, "\r\n", &save);
         line; line = strtok_r(NULL, "\r\n", &save)) {
        if (strncmp(line, "ssid=", 5) == 0 &&
            strcmp(line + 5, wifi_selected_ssid) == 0) {
            same_ssid = 1;
            break;
        }
    }
    if (!same_ssid) return 0;

    char address[64];
    return wifi_get_ipv4_address(address, sizeof(address)) == 0;
}

static WifiSecurity wifi_parse_security(const char *flags) {
    if (strstr(flags, "SAE")) {
        if (strstr(flags, "WPA-PSK") || strstr(flags, "WPA2-PSK"))
            return WIFI_SECURITY_SAE;
        return WIFI_SECURITY_SAE_ONLY;
    }
    if (strstr(flags, "WPA-PSK") || strstr(flags, "WPA2-PSK") ||
        strstr(flags, "WPA3")) return WIFI_SECURITY_PSK;
    if (strstr(flags, "WPA-EAP") || strstr(flags, "WEP"))
        return WIFI_SECURITY_UNSUPPORTED;
    return WIFI_SECURITY_OPEN;
}

static void wifi_format_network_item(int index) {
    const WifiNetwork *network = &wifi_networks[index];
    int strength = network->signal_dbm > -50 ? 4 : network->signal_dbm > -60 ? 3 :
                   network->signal_dbm > -70 ? 2 : 1;
    const char *active_color = network->signal_dbm > -60 ? "32" :
                               network->signal_dbm > -70 ? "33" : "31";
    const char *security = network->security == WIFI_SECURITY_OPEN ? "OPEN" :
                           (network->security == WIFI_SECURITY_SAE ||
                            network->security == WIFI_SECURITY_SAE_ONLY) ? "WPA3" :
                           network->security == WIFI_SECURITY_UNSUPPORTED ? "EAP" : "WPA2";
    static char labels[WIFI_MAX_NETWORKS][160];
    int is_connected = wifi_connected_ssid[0] &&
                       strcmp(network->ssid, wifi_connected_ssid) == 0;

    /* Group dual-band SSIDs into one row. The label describes the bands
     * observed for this SSID: cyan 2.4G-only, orange 5G-only, green dual-band. */
    const char *band_label;
    const char *band_color;
    if (network->has_2ghz && network->has_5ghz) {
        band_label = "5G";
        band_color = "32";
    } else if (network->has_5ghz) {
        band_label = "5G";
        band_color = "38;5;208";
    } else {
        band_label = "2G";
        band_color = "36";
    }

    int used = snprintf(labels[index], sizeof(labels[index]), "%-23.23s %c %-4s ",
                        network->ssid, is_connected ? '*' : ' ', security);
    if (used < 0 || (size_t)used >= sizeof(labels[index])) return;
    int written = snprintf(labels[index] + used, sizeof(labels[index]) - (size_t)used,
                           "\033[%sm%s\033[0m ", band_color, band_label);
    if (written < 0 || (size_t)written >= sizeof(labels[index]) - (size_t)used) return;
    used += written;

    /* Fixed-width four-cell signal meter. Filled cells share one height;
       color communicates quality and dim dots preserve the meter width. */
    written = snprintf(labels[index] + used, sizeof(labels[index]) - (size_t)used,
                       "\033[%sm", active_color);
    if (written < 0 || (size_t)written >= sizeof(labels[index]) - (size_t)used)
        return;
    used += written;

    for (int i = 0; i < strength; ++i) {
        written = snprintf(labels[index] + used, sizeof(labels[index]) - (size_t)used, "▄");
        if (written < 0 || (size_t)written >= sizeof(labels[index]) - (size_t)used)
            return;
        used += written;
    }

    written = snprintf(labels[index] + used, sizeof(labels[index]) - (size_t)used,
                       "\033[0m\033[90m");
    if (written < 0 || (size_t)written >= sizeof(labels[index]) - (size_t)used)
        return;
    used += written;

    for (int i = strength; i < 4; ++i) {
        written = snprintf(labels[index] + used, sizeof(labels[index]) - (size_t)used, "▄");
        if (written < 0 || (size_t)written >= sizeof(labels[index]) - (size_t)used)
            return;
        used += written;
    }
    snprintf(labels[index] + used, sizeof(labels[index]) - (size_t)used, "\033[0m");
    menus[PAGE_WIFI].items[index] = labels[index];
}

static int wifi_parse_scan_results(const char *results, WifiNetwork *networks, int capacity) {
    char copy[8192];
    snprintf(copy, sizeof(copy), "%s", results);
    char *line = strchr(copy, '\n');
    if (!line) return 0;
    ++line;
    int count = 0;
    while (*line) {
        char *next = strchr(line, '\n');
        if (next) *next = '\0';
        char *save = NULL;
        (void)strtok_r(line, "\t", &save); /* BSSID */
        char *frequency = strtok_r(NULL, "\t", &save);
        char *signal = strtok_r(NULL, "\t", &save);
        char *flags = strtok_r(NULL, "\t", &save);
        char *ssid = strtok_r(NULL, "\t", &save);
        if (ssid && *ssid && flags && signal && frequency) {
            int frequency_mhz = atoi(frequency);
            int is_5ghz = frequency_mhz >= 5000;
            int duplicate = -1;

            /* One row per SSID. Aggregate the bands advertised by every
             * BSSID, while retaining the strongest signal/security details. */
            for (int i = 0; i < count; ++i) {
                if (strcmp(networks[i].ssid, ssid) == 0) {
                    duplicate = i;
                    break;
                }
            }

            if (duplicate >= 0) {
                WifiNetwork *network = &networks[duplicate];
                if (is_5ghz) network->has_5ghz = 1;
                else network->has_2ghz = 1;
                if (atoi(signal) > network->signal_dbm) {
                    network->signal_dbm = atoi(signal);
                    network->security = wifi_parse_security(flags);
                }
            } else if (count < capacity) {
                WifiNetwork *network = &networks[count++];
                memset(network, 0, sizeof(*network));
                snprintf(network->ssid, sizeof(network->ssid), "%s", ssid);
                network->security = wifi_parse_security(flags);
                network->signal_dbm = atoi(signal);
                network->has_5ghz = is_5ghz;
                network->has_2ghz = !is_5ghz;
            }
        }
        if (!next) break;
        line = next + 1;
    }
    return count;
}

static int wifi_scan_networks(void) {
    wifi_error[0] = '\0';
    wifi_network_count = 0;
    wifi_connected_ssid[0] = '\0';
    if (wifi_ensure_supplicant() != 0) goto scan_failed;
    wifi_update_connected_ssid();

    /* wifi_ensure_supplicant() has already waited for the control socket
     * when it starts the daemon. Do not repeat the same readiness polling here. */
    char response[8192];
    int scan_result = wifi_cli_capture("scan", response, sizeof(response), 2000);
    if (scan_result != 0 || (!strstr(response, "OK") && !strstr(response, "FAIL-BUSY"))) {
        snprintf(wifi_error, sizeof(wifi_error), "Wi-Fi scan request failed: %.90s",
                 response[0] ? response : "no response from wpa_supplicant");
        goto scan_failed;
    }

    /* Scan results are asynchronous. Poll frequently and accept a stable
     * result set instead of imposing the old 3-second minimum wait. */
    long long started = wifi_now_ms();
    long long deadline = started + 10000;
    char previous[8192] = "";
    int stable_count = 0;
    WifiNetwork parsed[WIFI_MAX_NETWORKS];
    while (wifi_now_ms() < deadline) {
        struct timespec pause = {0, 250000000L};
        nanosleep(&pause, NULL);
        if (wifi_cli_capture("scan_results", response, sizeof(response), 1500) != 0)
            continue;
        int count = wifi_parse_scan_results(response, parsed, WIFI_MAX_NETWORKS);
        if (count > 0) {
            if (strcmp(previous, response) == 0) ++stable_count;
            else {
                snprintf(previous, sizeof(previous), "%s", response);
                stable_count = 0;
            }
            /* Two identical snapshots, with a short minimum scan interval. */
            if (wifi_now_ms() - started >= 1000 && stable_count >= 1) {
                memcpy(wifi_networks, parsed, (size_t)count * sizeof(parsed[0]));
                wifi_network_count = count;
                break;
            }
        }
    }

    menus[PAGE_WIFI].count = wifi_network_count + 3;
    for (int i = 0; i < wifi_network_count; ++i) wifi_format_network_item(i);
    menus[PAGE_WIFI].items[wifi_network_count] = "------";
    menus[PAGE_WIFI].items[wifi_network_count + 1] = "Other network...";
    menus[PAGE_WIFI].items[wifi_network_count + 2] = "Rescan networks";

    /* Prefer the currently connected SSID; otherwise retain the first
       discovered network as the default selection. */
    menus[PAGE_WIFI].selected = wifi_network_count > 0 ? 0 : wifi_network_count + 1;
    if (wifi_connected_ssid[0]) {
        for (int i = 0; i < wifi_network_count; ++i) {
            if (strcmp(wifi_networks[i].ssid, wifi_connected_ssid) == 0) {
                menus[PAGE_WIFI].selected = i;
                break;
            }
        }
    }
    menus[PAGE_WIFI].subtitle = wifi_network_count > 0
        ? "Select a wireless network" : "No networks found. Try another scan or enter an SSID.";
    return wifi_network_count;

scan_failed:
    menus[PAGE_WIFI].count = 3;
    menus[PAGE_WIFI].items[0] = "------";
    menus[PAGE_WIFI].items[1] = "Other network...";
    menus[PAGE_WIFI].items[2] = "Rescan networks";
    menus[PAGE_WIFI].selected = 1;
    return -1;
}

static int wifi_select_network(int index) {
    if (index < 0 || index >= wifi_network_count) {
        snprintf(wifi_error, sizeof(wifi_error), "Invalid Wi-Fi selection");
        return -1;
    }
    if (wifi_networks[index].security == WIFI_SECURITY_UNSUPPORTED) {
        snprintf(wifi_error, sizeof(wifi_error), "Enterprise/WEP networks are not supported");
        return -1;
    }
    snprintf(wifi_selected_ssid, sizeof(wifi_selected_ssid), "%s", wifi_networks[index].ssid);
    wifi_name = wifi_selected_ssid;
    wifi_selected_security = wifi_networks[index].security;
    return 0;
}

static void wifi_select_manual(const char *ssid) {
    snprintf(wifi_selected_ssid, sizeof(wifi_selected_ssid), "%s", ssid ? ssid : "");
    wifi_name = wifi_selected_ssid;
    wifi_selected_security = WIFI_SECURITY_PSK;
}

static const char *wifi_last_error(void) {
    return wifi_error[0] ? wifi_error : "Wi-Fi operation failed";
}

static int wifi_write_dhcp_script(void) {
    /*
     * udhcpc's hook only records the lease.  Applying the address and route
     * from C lets us check every iproute2 exit status instead of relying on
     * udhcpc to propagate errors from a shell hook.
     */
    static const char script[] =
        "#!/bin/sh\n"
        "set -f\n"
        "case \"${1:-}\" in\n"
        "  bound|renew)\n"
        "    umask 077\n"
        "    tmp='" WIFI_DHCP_LEASE_FILE ".'$$\n"
        "    {\n"
        "      printf 'ip=%s\\n' \"${ip:-}\"\n"
        "      printf 'subnet=%s\\n' \"${subnet:-}\"\n"
        "      printf 'router=%s\\n' \"${router:-}\"\n"
        "      printf 'dns=%s\\n' \"${dns:-}\"\n"
        "      printf 'domain=%s\\n' \"${domain:-}\"\n"
        "    } > \"$tmp\" && mv -f \"$tmp\" '" WIFI_DHCP_LEASE_FILE "'\n"
        "    ;;\n"
        "  deconfig) rm -f '" WIFI_DHCP_LEASE_FILE "' ;;\n"
        "esac\n"
        "exit 0\n";

    FILE *file = fopen(WIFI_DHCP_SCRIPT_FILE, "w");
    if (!file) {
        snprintf(wifi_error, sizeof(wifi_error), "Cannot create DHCP lease script");
        return -1;
    }
    size_t length = sizeof(script) - 1;
    int failed = fwrite(script, 1, length, file) != length;
    if (fclose(file) != 0) failed = 1;
    if (!failed && chmod(WIFI_DHCP_SCRIPT_FILE, 0700) != 0) failed = 1;
    if (failed) {
        unlink(WIFI_DHCP_SCRIPT_FILE);
        snprintf(wifi_error, sizeof(wifi_error), "Cannot prepare DHCP lease script");
        return -1;
    }
    return 0;
}

static int wifi_ipv4_valid(const char *value) {
    struct in_addr address;
    return value && inet_pton(AF_INET, value, &address) == 1;
}

static int wifi_netmask_prefix(const char *mask) {
    struct in_addr address;
    if (!mask || inet_pton(AF_INET, mask, &address) != 1) return -1;
    uint32_t bits = ntohl(address.s_addr);
    int prefix = 0;
    int zero_seen = 0;
    for (int bit = 31; bit >= 0; --bit) {
        int set = (bits >> bit) & 1U;
        if (set && zero_seen) return -1;
        if (set) ++prefix;
        else zero_seen = 1;
    }
    return prefix;
}

static int wifi_read_dhcp_lease(char *ip, size_t ip_size,
                                char *subnet, size_t subnet_size,
                                char *router, size_t router_size,
                                char *dns, size_t dns_size,
                                char *domain, size_t domain_size) {
    FILE *file = fopen(WIFI_DHCP_LEASE_FILE, "r");
    if (!file) return -1;
    char line[512];
    while (fgets(line, sizeof(line), file)) {
        char *newline = strpbrk(line, "\r\n");
        if (newline) *newline = '\0';
        char *equals = strchr(line, '=');
        if (!equals) continue;
        *equals++ = '\0';
        char *destination = NULL;
        size_t destination_size = 0;
        if (strcmp(line, "ip") == 0) { destination = ip; destination_size = ip_size; }
        else if (strcmp(line, "subnet") == 0) { destination = subnet; destination_size = subnet_size; }
        else if (strcmp(line, "router") == 0) { destination = router; destination_size = router_size; }
        else if (strcmp(line, "dns") == 0) { destination = dns; destination_size = dns_size; }
        else if (strcmp(line, "domain") == 0) { destination = domain; destination_size = domain_size; }
        if (destination && destination_size)
            snprintf(destination, destination_size, "%s", equals);
    }
    fclose(file);
    return wifi_ipv4_valid(ip) ? 0 : -1;
}

static int wifi_extract_lease_ip(const char *output, char *ip, size_t ip_size) {
    if (!output || !ip || ip_size == 0) return -1;

    /* BusyBox udhcpc commonly prints: "lease of 192.0.2.10 obtained".
     * Use this as a fallback when a vendor/minimal build does not export the
     * expected variables to its -s hook. */
    const char *marker = output;
    while ((marker = strstr(marker, "lease of ")) != NULL) {
        marker += strlen("lease of ");
        char candidate[64];
        size_t length = 0;
        while (marker[length] &&
               (isdigit((unsigned char)marker[length]) || marker[length] == '.') &&
               length < sizeof(candidate) - 1) {
            ++length;
        }
        if (length > 0) {
            memcpy(candidate, marker, length);
            candidate[length] = '\0';
            if (wifi_ipv4_valid(candidate)) {
                snprintf(ip, ip_size, "%s", candidate);
                return 0;
            }
        }
        marker += length;
    }
    return -1;
}

static int wifi_apply_dhcp_lease(const char *dhcp_output) {
    char ip[64] = "", subnet[64] = "", router[256] = "";
    char dns[256] = "", domain[128] = "";
    if (wifi_read_dhcp_lease(ip, sizeof(ip), subnet, sizeof(subnet),
                             router, sizeof(router), dns, sizeof(dns),
                             domain, sizeof(domain)) != 0) {
        /* Some BusyBox builds print the assigned address but omit the
         * standard environment variables expected by the lease hook.
         * Recover the address from udhcpc output; /24 is only a fallback
         * when the hook did not provide a subnet mask. */
        if (wifi_extract_lease_ip(dhcp_output, ip, sizeof(ip)) != 0) {
            char diagnostic[96] = "";
            FILE *lease = fopen(WIFI_DHCP_LEASE_FILE, "r");
            if (lease) {
                if (fgets(diagnostic, sizeof(diagnostic), lease)) {
                    char *end = strpbrk(diagnostic, "\r\n");
                    if (end) *end = '\0';
                }
                fclose(lease);
            }
            if (diagnostic[0])
                snprintf(wifi_error, sizeof(wifi_error), "DHCP lease hook: %.115s", diagnostic);
            else
                snprintf(wifi_error, sizeof(wifi_error),
                         "DHCP got no IPv4 address (udhcpc output: %.75s)",
                         dhcp_output && dhcp_output[0] ? dhcp_output : "empty");
            return -1;
        }
    }

    int prefix = subnet[0] ? wifi_netmask_prefix(subnet) : 24;
    if (prefix < 0) {
        snprintf(wifi_error, sizeof(wifi_error), "DHCP supplied an invalid subnet mask");
        return -1;
    }
    char address_cidr[96];
    snprintf(address_cidr, sizeof(address_cidr), "%s/%d", ip, prefix);
    char *address_args[] = {"ip", "-4", "addr", "replace", address_cidr,
                            "dev", wifi_interface, NULL};
    if (wifi_exec(address_args, 5000) != 0) {
        snprintf(wifi_error, sizeof(wifi_error), "Cannot configure DHCP address %s", address_cidr);
        return -1;
    }

    /* Use the first valid router offered by DHCP, if one is present. */
    char gateway[64] = "";
    char router_copy[sizeof(router)];
    snprintf(router_copy, sizeof(router_copy), "%s", router);
    char *save = NULL;
    for (char *candidate = strtok_r(router_copy, " \t", &save); candidate;
         candidate = strtok_r(NULL, " \t", &save)) {
        if (wifi_ipv4_valid(candidate)) {
            snprintf(gateway, sizeof(gateway), "%s", candidate);
            break;
        }
    }
    if (gateway[0]) {
        char *route_args[] = {"ip", "-4", "route", "replace", "default",
                              "via", gateway, "dev", wifi_interface, NULL};
        if (wifi_exec(route_args, 5000) != 0) {
            snprintf(wifi_error, sizeof(wifi_error), "IP assigned, but default route via %s failed", gateway);
            return -1;
        }
    }

    if (dns[0]) {
        char temp_path[128];
        snprintf(temp_path, sizeof(temp_path), "/etc/resolv.conf.pibrick.%ld", (long)getpid());
        FILE *resolv = fopen(temp_path, "w");
        if (!resolv) {
            snprintf(wifi_error, sizeof(wifi_error), "IP assigned, but cannot write DNS configuration");
            return -1;
        }
        char dns_copy[sizeof(dns)];
        snprintf(dns_copy, sizeof(dns_copy), "%s", dns);
        char *dns_save = NULL;
        for (char *server = strtok_r(dns_copy, " \t", &dns_save); server;
             server = strtok_r(NULL, " \t", &dns_save)) {
            if (wifi_ipv4_valid(server)) fprintf(resolv, "nameserver %s\n", server);
        }
        if (domain[0]) fprintf(resolv, "search %s\n", domain);
        int failed = ferror(resolv);
        if (fclose(resolv) != 0) failed = 1;
        if (!failed && rename(temp_path, "/etc/resolv.conf") != 0) failed = 1;
        if (failed) {
            unlink(temp_path);
            snprintf(wifi_error, sizeof(wifi_error), "IP assigned, but DNS configuration failed");
            return -1;
        }
    }

    char address_output[1024];
    char *show_args[] = {"ip", "-4", "addr", "show", "dev", wifi_interface, NULL};
    if (wifi_capture(show_args, address_output, sizeof(address_output), 3000) != 0) {
        snprintf(wifi_error, sizeof(wifi_error), "Cannot verify configured IPv4 address");
        return -1;
    }
    char expected[96];
    snprintf(expected, sizeof(expected), "inet %s/", ip);
    if (!strstr(address_output, expected)) {
        snprintf(wifi_error, sizeof(wifi_error), "DHCP address %s was not applied to %s", ip, wifi_interface);
        return -1;
    }
    return 0;
}

/* Synchronize the system clock before the installer performs HTTPS requests.
 * The CM5 may boot without a battery-backed RTC, leaving the clock at 1970.
 * Prefer a standalone ntpd applet, but also support BusyBox builds that do not
 * install an ntpd symlink.
 */
static int wifi_sync_system_time(void) {
    static const char *ntp_servers[] = {
        "pool.ntp.org",
        "0.pool.ntp.org",
        "1.pool.ntp.org",
        "2.pool.ntp.org",
        "3.pool.ntp.org",
        "time.cloudflare.com",
        "time.google.com"
    };
    static const char *ntpd_paths[] = {
        "/usr/sbin/ntpd", "/sbin/ntpd", "/usr/bin/ntpd", "/bin/ntpd"
    };

    char *ntpd_argv[] = {"ntpd", "-n", "-q", "-p", NULL, NULL};
    char *busybox_argv[] = {
        "/bin/busybox", "ntpd", "-n", "-q", "-p", NULL, NULL
    };
    char *usr_busybox_argv[] = {
        "/usr/bin/busybox", "ntpd", "-n", "-q", "-p", NULL, NULL
    };

    int have_ntpd = 0;
    for (size_t i = 0; i < sizeof(ntpd_paths) / sizeof(ntpd_paths[0]); ++i) {
        if (access(ntpd_paths[i], X_OK) == 0) {
            ntpd_argv[0] = (char *)ntpd_paths[i];
            have_ntpd = 1;
            break;
        }
    }

    char *const *ntpd_command = NULL;
    if (have_ntpd) {
        ntpd_command = ntpd_argv;
    } else if (access("/bin/busybox", X_OK) == 0) {
        ntpd_command = busybox_argv;
    } else if (access("/usr/bin/busybox", X_OK) == 0) {
        ntpd_command = usr_busybox_argv;
    } else {
        snprintf(wifi_error, sizeof(wifi_error),
                 "Wi-Fi connected, but NTP client is missing (enable BusyBox NTPD)");
        return -1;
    }

    /* Try several independent NTP providers. Each attempt is bounded so one
     * unreachable server cannot prevent trying the remaining servers. Keep
     * cycling through the providers until the system clock is synchronized. */
    const time_t minimum_valid_time = (time_t)1704067200; /* 2024-01-01 UTC */
    const int server_timeout_ms = 6000;

    for (;;) {
        for (size_t i = 0;
             i < sizeof(ntp_servers) / sizeof(ntp_servers[0]); ++i) {
            if (time(NULL) >= minimum_valid_time) return 0;

            ntpd_argv[4] = (char *)ntp_servers[i];
            busybox_argv[5] = (char *)ntp_servers[i];
            usr_busybox_argv[5] = (char *)ntp_servers[i];

            (void)wifi_exec((char *const *)ntpd_command, server_timeout_ms);

            /* ntpd may set the clock even if its process reaches the timeout
             * while exiting, so verify the clock after every server attempt. */
            if (time(NULL) >= minimum_valid_time) return 0;
        }

        /* Do not keep retrying after Wi-Fi itself has disconnected. */
        char status[2048];
        if (wifi_cli_capture("status", status, sizeof(status), 1500) != 0 ||
            !strstr(status, "wpa_state=COMPLETED")) {
            snprintf(wifi_error, sizeof(wifi_error),
                     "Wi-Fi disconnected while synchronizing system time");
            return -1;
        }

        sleep(1);
    }
}

static int wifi_connect_network(void) {
    /* This performs interface discovery/link-up once and ensures the control
     * socket is ready. Avoid repeating those same setup commands below. */
    if (wifi_ensure_supplicant() != 0) return -1;

    /* The Wi-Fi manager may be reopened while this same network is still
     * connected. If association and Internet access are healthy, continue
     * immediately without stopping wpa_supplicant, requesting DHCP, or
     * synchronizing time again. */
    if (wifi_ensure_supplicant() == 0 && wifi_selected_network_is_online()) {
        wifi_error[0] = '\0';
        if (wifi_selected_security != WIFI_SECURITY_OPEN)
            wifi_remember_password(wifi_selected_ssid, wifi_password);
        return 0;
    }

    if (wifi_selected_security != WIFI_SECURITY_OPEN &&
        (wifi_password_len < 8 || wifi_password_len > 63)) {
        snprintf(wifi_error, sizeof(wifi_error), "Wi-Fi password must be 8-63 characters");
        return -1;
    }
    wifi_stop_owned_supplicant();
    if (wifi_write_config(wifi_selected_ssid, wifi_password, wifi_selected_security) != 0)
        return -1;
    if (wifi_start_supplicant() != 0) return -1;

    int connected = 0;
    long long deadline = wifi_now_ms() + 30000;
    while (wifi_now_ms() < deadline) {
        char status[2048];
        if (wifi_cli_capture("status", status, sizeof(status), 2500) == 0 &&
            strstr(status, "wpa_state=COMPLETED")) {
            connected = 1;
            break;
        }
        struct timespec pause = {1, 0};
        nanosleep(&pause, NULL);
    }
    if (!connected) {
        snprintf(wifi_error, sizeof(wifi_error), "Wi-Fi authentication failed or timed out");
        return -1;
    }

    /* Create our own lease hook so the installer does not depend on a
     * distribution-specific BusyBox default.script being packaged. */
    if (wifi_write_dhcp_script() != 0) return -1;

    char dhcp_output[1024];
    const char *udhcpc = NULL;
    static const char *udhcpc_paths[] = {
        "/sbin/udhcpc", "/usr/sbin/udhcpc", "/bin/udhcpc", "/usr/bin/udhcpc"
    };
    for (size_t i = 0; i < sizeof(udhcpc_paths) / sizeof(udhcpc_paths[0]); ++i) {
        if (access(udhcpc_paths[i], X_OK) == 0) { udhcpc = udhcpc_paths[i]; break; }
    }
    char *dhcp[16];
    int dhcp_argc = 0;
    if (udhcpc) {
        dhcp[dhcp_argc++] = (char *)udhcpc;
    } else if (access("/bin/busybox", X_OK) == 0) {
        /* Some minimal Buildroot images enable the udhcpc applet but omit
         * its standalone symlink. */
        dhcp[dhcp_argc++] = "/bin/busybox";
        dhcp[dhcp_argc++] = "udhcpc";
    } else if (access("/usr/bin/busybox", X_OK) == 0) {
        dhcp[dhcp_argc++] = "/usr/bin/busybox";
        dhcp[dhcp_argc++] = "udhcpc";
    } else {
        dhcp[dhcp_argc++] = "udhcpc";
    }
    dhcp[dhcp_argc++] = "-f";
    dhcp[dhcp_argc++] = "-q";
    dhcp[dhcp_argc++] = "-n";
    dhcp[dhcp_argc++] = "-t";
    dhcp[dhcp_argc++] = "5";
    dhcp[dhcp_argc++] = "-T";
    dhcp[dhcp_argc++] = "3";
    dhcp[dhcp_argc++] = "-i";
    dhcp[dhcp_argc++] = wifi_interface;
    dhcp[dhcp_argc++] = "-s";
    dhcp[dhcp_argc++] = WIFI_DHCP_SCRIPT_FILE;
    dhcp[dhcp_argc] = NULL;
    unlink(WIFI_DHCP_LEASE_FILE);
    int dhcp_result = wifi_capture(dhcp, dhcp_output, sizeof(dhcp_output), 30000);
    if (dhcp_result != 0) {
        /* Keep the useful BusyBox diagnostic on screen when available. */
        char *message = dhcp_output;
        char *last_line = NULL;
        for (char *line = dhcp_output; *line;) {
            while (*line == '\n' || *line == '\r' || *line == ' ' || *line == '\t')
                ++line;
            if (!*line) break;
            last_line = line;
            char *end = strpbrk(line, "\r\n");
            if (!end) break;
            *end = '\0';
            line = end + 1;
        }
        if (last_line) {
            message = last_line;
            snprintf(wifi_error, sizeof(wifi_error), "DHCP failed: %.115s", message);
        } else {
            snprintf(wifi_error, sizeof(wifi_error),
                     "DHCP client failed (udhcpc exit/timeout; check BusyBox DHCP support)");
        }
        return -1;
    }

    /* Apply the lease explicitly in C and verify the exact assigned address. */
    if (wifi_apply_dhcp_lease(dhcp_output) != 0) return -1;

    /* DNS and routing are now configured. Synchronize the clock before the
     * next screen fetches GitHub releases over HTTPS. */
    if (wifi_sync_system_time() != 0) return -1;

    /* Cache credentials only after the complete connection workflow succeeds.
     * The cache is in-memory and is cleared automatically when the installer
     * exits or reboots. */
    if (wifi_selected_security != WIFI_SECURITY_OPEN)
        wifi_remember_password(wifi_selected_ssid, wifi_password);

    return 0;
}

#endif /* !PIBRICK_TUI_NATIVE */
