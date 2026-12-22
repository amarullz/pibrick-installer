/* piBrick OS image downloader.
 * Included by installer_tui.c; do not compile this file separately.
 *
 * Downloads the selected release image into a private temporary directory,
 * updates the existing TUI progress bar, and verifies the SHA-256 digest
 * supplied by the selected GitHub release asset.
 */

#include <ctype.h>
#include <strings.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#define DOWNLOAD_TEMP_TEMPLATE "/tmp/pibrick-installer.XXXXXX"
#define DOWNLOAD_PROGRESS_BUFFER 256

static void download_refresh_progress(void) {
    int rows = 24, cols = 80;
    (void)terminal_size(&rows, &cols);
    draw_progress_update(rows, cols);
}

static int download_parse_percent(const char *buffer, size_t length) {
    for (size_t i = 0; i < length; ++i) {
        if (buffer[i] != '%') continue;

        size_t start = i;
        while (start > 0 &&
               (isdigit((unsigned char)buffer[start - 1]) ||
                buffer[start - 1] == '.')) {
            --start;
        }
        if (start == i) continue;

        char number[16];
        size_t n = i - start;
        if (n >= sizeof(number)) continue;
        memcpy(number, buffer + start, n);
        number[n] = '\0';

        char *end = NULL;
        double value = strtod(number, &end);
        if (end && *end == '\0' && value >= 0.0 && value <= 100.0)
            return (int)value;
    }
    return -1;
}

/* Returns 0 on success, -1 on network/download error, -2 when cancelled. */
static int download_confirm_cancel(pid_t child) {
    const char *old_title = menus[PAGE_DOWNLOAD].title;
    const char *old_subtitle = menus[PAGE_DOWNLOAD].subtitle;
    const char *old_item0 = menus[PAGE_DOWNLOAD].items[0];
    const char *old_item1 = menus[PAGE_DOWNLOAD].items[1];
    int old_count = menus[PAGE_DOWNLOAD].count;
    int old_selected = menus[PAGE_DOWNLOAD].selected;

    (void)kill(child, SIGSTOP);
    menus[PAGE_DOWNLOAD].title = "Cancel image download?";
    menus[PAGE_DOWNLOAD].subtitle = "Y: cancel and delete  |  N: continue";
    menus[PAGE_DOWNLOAD].items[0] = "Continue downloading (Enter)";
    menus[PAGE_DOWNLOAD].items[1] = "Cancel and delete (Y)";
    menus[PAGE_DOWNLOAD].count = 2;
    menus[PAGE_DOWNLOAD].selected = 0;
    draw_screen();

    int decision = 0;
    while (running) {
        struct pollfd input = { .fd = STDIN_FILENO, .events = POLLIN };
        int ready = poll(&input, 1, 100);
        if (ready <= 0 || !(input.revents & POLLIN)) continue;
        int key = read_key();
        if (key == 'y' || key == 'Y' || key == '2') { decision = 1; break; }
        if (key == 'n' || key == 'N' || key == '1' || key == 13 || key == ' ') {
            decision = menus[PAGE_DOWNLOAD].selected == 1 ? 1 : 0;
            break;
        }
        if (key == 1001 || key == 1002) {
            menus[PAGE_DOWNLOAD].selected = menus[PAGE_DOWNLOAD].selected ? 0 : 1;
            draw_screen();
        }
    }

    menus[PAGE_DOWNLOAD].title = old_title;
    menus[PAGE_DOWNLOAD].subtitle = old_subtitle;
    menus[PAGE_DOWNLOAD].items[0] = old_item0;
    menus[PAGE_DOWNLOAD].items[1] = old_item1;
    menus[PAGE_DOWNLOAD].count = old_count;
    menus[PAGE_DOWNLOAD].selected = old_selected;

    if (decision) {
        /* A SIGSTOPped child cannot act on SIGTERM until it is continued.
         * Resume it after sending SIGTERM, then reap it before returning. */
        (void)kill(child, SIGTERM);
        (void)kill(child, SIGCONT);
        int status = 0;
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) { }
        return 1;
    }
    (void)kill(child, SIGCONT);
    draw_screen();
    return 0;
}


static unsigned long long download_parse_content_range(const char *headers) {
    const char *line = headers;
    unsigned long long range_total = 0;
    unsigned long long content_length = 0;
    int final_status = 0;

    while (*line) {
        const char *line_end = strstr(line, "\n");
        size_t line_length = line_end ? (size_t)(line_end - line) : strlen(line);
        while (line_length > 0 && (line[line_length - 1] == '\r' ||
                                   line[line_length - 1] == '\n'))
            --line_length;

        if (line_length >= 5 && strncasecmp(line, "HTTP/", 5) == 0) {
            const char *space = memchr(line, ' ', line_length);
            final_status = space ? atoi(space + 1) : 0;
        } else if (line_length >= 14 &&
                   strncasecmp(line, "Content-Range:", 14) == 0) {
            const char *slash = memchr(line, '/', line_length);
            if (slash && (size_t)(line + line_length - slash) > 1 && slash[1] != '*') {
                char number[32];
                size_t n = (size_t)(line + line_length - (slash + 1));
                if (n >= sizeof(number)) n = sizeof(number) - 1;
                memcpy(number, slash + 1, n);
                number[n] = '\0';
                char *end = NULL;
                unsigned long long value = strtoull(number, &end, 10);
                if (end != number && value > 0) range_total = value;
            }
        } else if (line_length >= 15 &&
                   strncasecmp(line, "Content-Length:", 15) == 0) {
            const char *value_start = line + 15;
            while (value_start < line + line_length &&
                   (*value_start == ' ' || *value_start == '\t'))
                ++value_start;
            char number[32];
            size_t n = (size_t)(line + line_length - value_start);
            if (n >= sizeof(number)) n = sizeof(number) - 1;
            memcpy(number, value_start, n);
            number[n] = '\0';
            char *end = NULL;
            unsigned long long value = strtoull(number, &end, 10);
            if (end != number && value > 0) content_length = value;
        }

        if (!line_end) break;
        line = line_end + 1;
    }

    if (range_total > 0) return range_total;
    /* Some servers ignore Range. In that case the final 200 Content-Length
     * still describes the complete object (the request is size-limited). */
    if (final_status == 200 && content_length > 0) return content_length;
    return 0;
}

static unsigned long long download_remote_size(const char *url) {
    /* First try a one-byte range request. Unlike HEAD, this works with many
     * CDNs that do not implement HEAD or omit its Content-Length. The
     * max-filesize guard prevents downloading the whole image if Range is
     * ignored by the server. */
    int pipefd[2];
    if (pipe(pipefd) == 0) {
        pid_t child = fork();
        if (child == 0) {
            close(pipefd[0]);
            (void)dup2(pipefd[1], STDOUT_FILENO);
            close(pipefd[1]);
            int nullfd = open("/dev/null", O_WRONLY);
            if (nullfd >= 0) {
                (void)dup2(nullfd, STDERR_FILENO);
                close(nullfd);
            }
            execlp("curl", "curl", "--range", "0-0", "--location",
                   "--silent", "--show-error", "--connect-timeout", "5",
                   "--max-time", "8", "--max-filesize", "1",
                   "--dump-header", "-", "--output", "/dev/null",
                   url, (char *)NULL);
            _exit(127);
        }
        if (child > 0) {
            close(pipefd[1]);
            char headers[16384];
            size_t used = 0;
            for (;;) {
                char chunk[1024];
                ssize_t n = read(pipefd[0], chunk, sizeof(chunk));
                if (n > 0) {
                    size_t copy = (size_t)n;
                    if (copy > sizeof(headers) - 1 - used)
                        copy = sizeof(headers) - 1 - used;
                    if (copy > 0) {
                        memcpy(headers + used, chunk, copy);
                        used += copy;
                    }
                } else if (n == 0) {
                    break;
                } else if (errno != EINTR) {
                    break;
                }
            }
            close(pipefd[0]);
            headers[used] = '\0';

            int status = 0;
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) { }
            unsigned long long size = download_parse_content_range(headers);
            if (size > 0) return size;
        } else {
            close(pipefd[0]);
            close(pipefd[1]);
        }
    }

    /* Fall back to HEAD for servers where the range request is unavailable. */
    if (pipe(pipefd) != 0) return 0;

    pid_t child = fork();
    if (child < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return 0;
    }

    if (child == 0) {
        close(pipefd[0]);
        (void)dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) {
            (void)dup2(nullfd, STDERR_FILENO);
            close(nullfd);
        }
        execlp("curl", "curl", "--head", "--location", "--silent", "--show-error",
               "--fail", "--connect-timeout", "5", "--max-time", "8",
               "--output", "/dev/null", "--write-out", "%{remote_filesize}",
               url, (char *)NULL);
        _exit(127);
    }

    close(pipefd[1]);
    char output[64] = {0};
    size_t used = 0;
    for (;;) {
        ssize_t n = read(pipefd[0], output + used, sizeof(output) - used - 1);
        if (n > 0) {
            used += (size_t)n;
            if (used + 1 >= sizeof(output)) break;
        } else if (n == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    close(pipefd[0]);

    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) { }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return 0;

    char *end = NULL;
    unsigned long long value = strtoull(output, &end, 10);
    if (end == output || value == 0) return 0;
    return value;
}

static int download_run_curl(const char *url, const char *destination) {
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        snprintf(download_error, sizeof(download_error), "Cannot create download pipe");
        return -1;
    }

    pid_t child = fork();
    if (child < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        snprintf(download_error, sizeof(download_error), "Cannot start curl");
        return -1;
    }

    if (child == 0) {
        close(pipefd[0]);
        if (dup2(pipefd[1], STDERR_FILENO) < 0) _exit(126);
        close(pipefd[1]);

        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) {
            (void)dup2(nullfd, STDOUT_FILENO);
            close(nullfd);
        }

        execlp("curl", "curl",
               "--fail", "--location", "--show-error", "--progress-bar",
               "--retry", "2", "--retry-delay", "2",
               "--connect-timeout", "15", "--continue-at", "-",
               "--output", destination, url, (char *)NULL);
        _exit(127);
    }

    close(pipefd[1]);
    int flags = fcntl(pipefd[0], F_GETFL, 0);
    if (flags >= 0) (void)fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);

    char progress_buffer[DOWNLOAD_PROGRESS_BUFFER];
    size_t progress_used = 0;
    int pipe_open = 1;
    int child_done = 0;
    int child_status = 0;
    int cancelled = 0;
    struct timespec started_at, last_rate_at;
    unsigned long long last_rate_bytes = 0;
    (void)clock_gettime(CLOCK_MONOTONIC, &started_at);
    last_rate_at = started_at;
    struct stat initial_stat;
    if (stat(destination, &initial_stat) == 0 && initial_stat.st_size > 0)
        last_rate_bytes = (unsigned long long)initial_stat.st_size;

    while (pipe_open || !child_done) {
        struct pollfd pfds[2] = {
            { .fd = pipefd[0], .events = POLLIN | POLLHUP },
            { .fd = STDIN_FILENO, .events = POLLIN }
        };
        int poll_result = poll(pfds, 2, 200);
        if (poll_result > 0 && (pfds[1].revents & POLLIN)) {
            int key = read_key();
            if (key == 'c' || key == 'C') {
                if (download_confirm_cancel(child)) {
                    cancelled = 1;
                    child_done = 1;
                    (void)waitpid(child, &child_status, 0);
                    break;
                }
            }
        }
        struct pollfd pfd = pfds[0];
        if (poll_result > 0 && (pfd.revents & (POLLIN | POLLHUP))) {
            char chunk[512];
            ssize_t count;
            while ((count = read(pipefd[0], chunk, sizeof(chunk))) > 0) {
                for (ssize_t i = 0; i < count; ++i) {
                    char c = chunk[i];
                    if (c == '%' || c == '\r' || c == '\n') {
                        if (c == '%') {
                            if (progress_used < sizeof(progress_buffer))
                                progress_buffer[progress_used++] = c;
                            int percent = download_parse_percent(progress_buffer, progress_used);
                            if (percent >= 0) {
                                if (percent > 99) percent = 99;
                                if (percent != progress_value) {
                                    progress_value = percent;
                                    download_refresh_progress();
                                }
                            }
                        }
                        progress_used = 0;
                    } else if (progress_used + 1 < sizeof(progress_buffer)) {
                        progress_buffer[progress_used++] = c;
                    } else {
                        progress_used = 0;
                    }
                }
            }
            if (count == 0 || (pfd.revents & POLLHUP)) pipe_open = 0;
        }

        struct stat current_stat;
        if (stat(destination, &current_stat) == 0 && current_stat.st_size >= 0) {
            progress_current_bytes = (unsigned long long)current_stat.st_size;
            struct timespec now;
            (void)clock_gettime(CLOCK_MONOTONIC, &now);
            double elapsed = (double)(now.tv_sec - last_rate_at.tv_sec) +
                             (double)(now.tv_nsec - last_rate_at.tv_nsec) / 1000000000.0;
            if (elapsed >= 0.25) {
                progress_speed_bytes_sec =
                    (double)(progress_current_bytes - last_rate_bytes) / elapsed;
                last_rate_bytes = progress_current_bytes;
                last_rate_at = now;
            }
            if (progress_total_bytes > 0) {
                int byte_percent = (int)((progress_current_bytes * 100ULL) /
                                         progress_total_bytes);
                if (byte_percent > 99) byte_percent = 99;
                if (byte_percent > progress_value) progress_value = byte_percent;
            }
            if (elapsed >= 0.25) download_refresh_progress();
        }

        if (!child_done) {
            pid_t result = waitpid(child, &child_status, WNOHANG);
            if (result == child) child_done = 1;
            else if (result < 0 && errno != EINTR) child_done = 1;
        }
    }

    close(pipefd[0]);
    if (cancelled) return -2;
    if (!child_done) {
        while (waitpid(child, &child_status, 0) < 0 && errno == EINTR) { }
    }

    if (!WIFEXITED(child_status) || WEXITSTATUS(child_status) != 0) {
        if (WIFEXITED(child_status) && WEXITSTATUS(child_status) == 127)
            snprintf(download_error, sizeof(download_error), "curl is not installed");
        else
            snprintf(download_error, sizeof(download_error), "Image download failed");
        return -1;
    }
    return 0;
}

static int download_verify_sha256(const char *filename, const char *expected) {
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        snprintf(download_error, sizeof(download_error), "Cannot verify image checksum");
        return -1;
    }

    pid_t child = fork();
    if (child < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        snprintf(download_error, sizeof(download_error), "Cannot start sha256sum");
        return -1;
    }

    if (child == 0) {
        close(pipefd[0]);
        if (dup2(pipefd[1], STDOUT_FILENO) < 0) _exit(126);
        close(pipefd[1]);
        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) {
            (void)dup2(nullfd, STDERR_FILENO);
            close(nullfd);
        }
        execlp("sha256sum", "sha256sum", filename, (char *)NULL);
        _exit(127);
    }

    close(pipefd[1]);
    char output[128];
    size_t used = 0;
    char chunk[256];
    for (;;) {
        ssize_t count = read(pipefd[0], chunk, sizeof(chunk));
        if (count > 0) {
            size_t copy = (size_t)count;
            if (copy > sizeof(output) - 1 - used)
                copy = sizeof(output) - 1 - used;
            if (copy > 0) {
                memcpy(output + used, chunk, copy);
                used += copy;
            }
        } else if (count == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    close(pipefd[0]);
    output[used] = '\0';

    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) { }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        snprintf(download_error, sizeof(download_error), "sha256sum is unavailable or failed");
        return -1;
    }

    if (used < 64) {
        snprintf(download_error, sizeof(download_error), "Invalid checksum output");
        return -1;
    }

    for (size_t i = 0; i < 64; ++i) {
        if (tolower((unsigned char)output[i]) != tolower((unsigned char)expected[i])) {
            snprintf(download_error, sizeof(download_error), "SHA-256 verification failed");
            return -1;
        }
    }
    return 0;
}

static int download_prepare_temp(void) {
    if (download_directory[0]) return 0;

    char template_path[] = DOWNLOAD_TEMP_TEMPLATE;
    char *directory = mkdtemp(template_path);
    if (!directory) {
        snprintf(download_error, sizeof(download_error), "Cannot create temporary directory");
        return -1;
    }

    int written = snprintf(download_directory, sizeof(download_directory), "%s", directory);
    if (written <= 0 || (size_t)written >= sizeof(download_directory)) {
        rmdir(directory);
        download_directory[0] = '\0';
        snprintf(download_error, sizeof(download_error), "Temporary directory path is too long");
        return -1;
    }
    return 0;
}

static int download_selected_image(void) {
    if (selected_edition_index < 0 || selected_edition_index > 1 ||
        !release_editions[selected_edition_index].available) {
        snprintf(download_error, sizeof(download_error), "Selected edition is unavailable");
        return -1;
    }

    ReleaseEdition *edition = &release_editions[selected_edition_index];
    if (!release_is_safe_filename(edition->image_filename) ||
        !edition->image_url[0] || strlen(edition->sha256) != 64) {
        snprintf(download_error, sizeof(download_error), "Release image metadata is invalid");
        return -1;
    }

    if (download_prepare_temp() != 0) return -1;

    /* Keep an existing partial file so curl can resume it after a network error. */

    int written = snprintf(downloaded_image_path, sizeof(downloaded_image_path),
                           "%s/%s", download_directory, edition->image_filename);
    if (written <= 0 || (size_t)written >= sizeof(downloaded_image_path)) {
        downloaded_image_path[0] = '\0';
        snprintf(download_error, sizeof(download_error), "Image filename is too long");
        return -1;
    }

    download_error[0] = '\0';
    progress_value = 0;
    progress_current_bytes = 0;
    progress_total_bytes = download_remote_size(edition->image_url);
    progress_target_bytes = 0;
    progress_speed_bytes_sec = 0.0;
    struct stat existing_partial;
    if (stat(downloaded_image_path, &existing_partial) == 0 && existing_partial.st_size > 0)
        progress_current_bytes = (unsigned long long)existing_partial.st_size;
    download_refresh_progress();

    int curl_result = download_run_curl(edition->image_url, downloaded_image_path);
    if (curl_result == -2) {
        (void)unlink(downloaded_image_path);
        downloaded_image_path[0] = '\0';
        download_error[0] = '\0';
        return -2;
    }
    if (curl_result != 0) {
        /* Preserve the partial file for the next attempt (curl -C -). */
        return -1;
    }

    struct stat image_stat;
    if (stat(downloaded_image_path, &image_stat) != 0 || !S_ISREG(image_stat.st_mode) ||
        image_stat.st_size <= 0) {
        (void)unlink(downloaded_image_path);
        downloaded_image_path[0] = '\0';
        snprintf(download_error, sizeof(download_error), "Downloaded image is empty or missing");
        return -1;
    }

    progress_current_bytes = (unsigned long long)image_stat.st_size;
    if (progress_total_bytes == 0) progress_total_bytes = progress_current_bytes;
    progress_speed_bytes_sec = 0.0;
    menus[PAGE_DOWNLOAD].subtitle = "Download complete. Verifying SHA-256...";
    progress_value = 100;
    draw_screen();
    if (download_verify_sha256(downloaded_image_path, edition->sha256) != 0) {
        (void)unlink(downloaded_image_path);
        downloaded_image_path[0] = '\0';
        return -1;
    }

    menus[PAGE_DOWNLOAD].subtitle = "Download and SHA-256 verification complete";
    progress_value = 100;
    download_refresh_progress();
    return 0;
}

static void download_cleanup_temp(void) {
    if (downloaded_image_path[0]) {
        (void)unlink(downloaded_image_path);
        downloaded_image_path[0] = '\0';
    }
    if (download_directory[0]) {
        (void)rmdir(download_directory);
        download_directory[0] = '\0';
    }
}
