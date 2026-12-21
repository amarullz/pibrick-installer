/* Raw image writer for piBrick Installer.
 * Included by installer_tui.c; do not compile separately.
 * Decompresses the downloaded .img.xz stream directly onto the selected
 * block device. Post-write readback verification is intentionally omitted.
 */

#define FLASH_IO_BUFFER (1024U * 1024U)

static int flash_sysfs_is_same_disk_or_partition(dev_t disk_dev, dev_t candidate_dev) {
    if (disk_dev == candidate_dev) return 1;

    char disk_link[128];
    char candidate_link[128];
    char disk_real[PATH_MAX];
    char candidate_real[PATH_MAX];

    snprintf(disk_link, sizeof(disk_link), "/sys/dev/block/%u:%u",
             major(disk_dev), minor(disk_dev));
    snprintf(candidate_link, sizeof(candidate_link), "/sys/dev/block/%u:%u",
             major(candidate_dev), minor(candidate_dev));

    if (!realpath(disk_link, disk_real) || !realpath(candidate_link, candidate_real))
        return 0;

    size_t disk_len = strlen(disk_real);
    return strncmp(candidate_real, disk_real, disk_len) == 0 &&
           candidate_real[disk_len] == '/';
}

static int flash_target_in_use(dev_t target_dev) {
    FILE *mounts = setmntent("/proc/self/mounts", "r");
    if (mounts) {
        struct mntent *entry;
        while ((entry = getmntent(mounts)) != NULL) {
            struct stat st;
            if (stat(entry->mnt_fsname, &st) == 0 && S_ISBLK(st.st_mode) &&
                flash_sysfs_is_same_disk_or_partition(target_dev, st.st_rdev)) {
                char mounted_source[256];
                snprintf(mounted_source, sizeof(mounted_source), "%.255s", entry->mnt_fsname);
                endmntent(mounts);
                snprintf(flash_error, sizeof(flash_error),
                         "Target or one of its partitions is mounted: %.100s", mounted_source);
                return 1;
            }
        }
        endmntent(mounts);
    }

    FILE *swaps = fopen("/proc/swaps", "r");
    if (swaps) {
        char line[512];
        if (fgets(line, sizeof(line), swaps) == NULL) { /* Header */
            fclose(swaps);
            return 0;
        }
        while (fgets(line, sizeof(line), swaps)) {
            char path[256];
            if (sscanf(line, "%255s", path) == 1) {
                struct stat st;
                if (stat(path, &st) == 0 && S_ISBLK(st.st_mode) &&
                    flash_sysfs_is_same_disk_or_partition(target_dev, st.st_rdev)) {
                    fclose(swaps);
                    snprintf(flash_error, sizeof(flash_error),
                             "Target or one of its partitions is active as swap");
                    return 1;
                }
            }
        }
        fclose(swaps);
    }
    return 0;
}

static int flash_get_uncompressed_size(const char *image_path, unsigned long long *size_out) {
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        snprintf(flash_error, sizeof(flash_error), "Cannot inspect compressed image");
        return -1;
    }

    pid_t child = fork();
    if (child < 0) {
        close(pipefd[0]); close(pipefd[1]);
        snprintf(flash_error, sizeof(flash_error), "Cannot start xz image inspector");
        return -1;
    }
    if (child == 0) {
        close(pipefd[0]);
        (void)dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) { (void)dup2(nullfd, STDERR_FILENO); close(nullfd); }
        execlp("xz", "xz", "--robot", "--list", "--", image_path, (char *)NULL);
        _exit(127);
    }

    close(pipefd[1]);
    char output[2048];
    size_t used = 0;
    for (;;) {
        ssize_t n = read(pipefd[0], output + used, sizeof(output) - 1 - used);
        if (n > 0) {
            used += (size_t)n;
            if (used == sizeof(output) - 1) break;
        } else if (n == 0) break;
        else if (errno != EINTR) break;
    }
    close(pipefd[0]);
    output[used] = '\0';

    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) { }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        snprintf(flash_error, sizeof(flash_error), "Unable to inspect image; is xz installed?");
        return -1;
    }

    char *line = output;
    while (line && *line) {
        char *next_line = strchr(line, '\n');
        if (next_line) *next_line = '\0';
        if (strncmp(line, "totals\t", 7) == 0 || strncmp(line, "name\t", 5) == 0) {
            char *save = NULL;
            char *field = strtok_r(line, "\t", &save);
            int index = 0;
            while (field) {
                if (index == 4) {
                    char *end = NULL;
                    unsigned long long value = strtoull(field, &end, 10);
                    if (end && *end == '\0' && value > 0) {
                        *size_out = value;
                        return 0;
                    }
                    break;
                }
                ++index;
                field = strtok_r(NULL, "\t", &save);
            }
        }
        if (!next_line) break;
        line = next_line + 1;
    }

    snprintf(flash_error, sizeof(flash_error), "Could not determine uncompressed image size");
    return -1;
}

static int flash_write_all(int fd, const unsigned char *buffer, size_t length) {
    size_t offset = 0;
    while (offset < length) {
        ssize_t n = write(fd, buffer + offset, length - offset);
        if (n > 0) offset += (size_t)n;
        else if (n < 0 && errno == EINTR) continue;
        else return -1;
    }
    return 0;
}

static int flash_selected_image(void) {
    struct stat image_st;
    struct stat target_st;
    unsigned long long image_size = 0;
    unsigned long long target_size = 0;

    if (!downloaded_image_path[0] ||
        stat(downloaded_image_path, &image_st) != 0 || !S_ISREG(image_st.st_mode) ||
        image_st.st_size <= 0) {
        snprintf(flash_error, sizeof(flash_error), "Downloaded image is missing or invalid");
        return -1;
    }

    if (strcmp(target_device_path, PIBRICK_EMMC_DEVICE_PATH) != 0 &&
        strcmp(target_device_path, PIBRICK_NVME_DEVICE_PATH) != 0) {
        snprintf(flash_error, sizeof(flash_error), "Refusing unknown installation target");
        return -1;
    }
    if (stat(target_device_path, &target_st) != 0 || !S_ISBLK(target_st.st_mode)) {
        snprintf(flash_error, sizeof(flash_error), "Selected storage device is no longer available");
        return -1;
    }

    if (flash_target_in_use(target_st.st_rdev)) return -1;
    if (flash_get_uncompressed_size(downloaded_image_path, &image_size) != 0) return -1;

    int target_fd = open(target_device_path, O_WRONLY | O_EXCL | O_CLOEXEC);
    if (target_fd < 0) {
        snprintf(flash_error, sizeof(flash_error), "Cannot open target %s: %.80s",
                 target_device_path, strerror(errno));
        return -1;
    }

    if (ioctl(target_fd, BLKGETSIZE64, &target_size) != 0) {
        snprintf(flash_error, sizeof(flash_error), "Cannot determine target device capacity");
        close(target_fd);
        return -1;
    }
    if (image_size > target_size) {
        snprintf(flash_error, sizeof(flash_error),
                 "Image is larger than target (needs %llu bytes; has %llu)",
                 image_size, target_size);
        close(target_fd);
        return -1;
    }

    int pipefd[2];
    if (pipe(pipefd) != 0) {
        snprintf(flash_error, sizeof(flash_error), "Cannot create image decompression pipe");
        close(target_fd);
        return -1;
    }

    pid_t child = fork();
    if (child < 0) {
        close(pipefd[0]); close(pipefd[1]); close(target_fd);
        snprintf(flash_error, sizeof(flash_error), "Cannot start image decompressor");
        return -1;
    }
    if (child == 0) {
        close(pipefd[0]);
        if (dup2(pipefd[1], STDOUT_FILENO) < 0) _exit(126);
        close(pipefd[1]);
        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) { (void)dup2(nullfd, STDERR_FILENO); close(nullfd); }
        execlp("xz", "xz", "--decompress", "--stdout", "--", downloaded_image_path, (char *)NULL);
        _exit(127);
    }

    close(pipefd[1]);
    unsigned char *buffer = malloc(FLASH_IO_BUFFER);
    if (!buffer) {
        (void)kill(child, SIGTERM);
        close(pipefd[0]); close(target_fd);
        while (waitpid(child, NULL, 0) < 0 && errno == EINTR) { }
        snprintf(flash_error, sizeof(flash_error), "Not enough memory to write image");
        return -1;
    }

    unsigned long long written = 0;
    progress_current_bytes = 0;
    progress_total_bytes = image_size;
    progress_target_bytes = target_size;
    progress_speed_bytes_sec = 0.0;
    struct timespec rate_at;
    (void)clock_gettime(CLOCK_MONOTONIC, &rate_at);
    unsigned long long rate_bytes = 0;
    int write_failed = 0;
    for (;;) {
        ssize_t n = read(pipefd[0], buffer, FLASH_IO_BUFFER);
        if (n > 0) {
            if (written + (unsigned long long)n > target_size ||
                flash_write_all(target_fd, buffer, (size_t)n) != 0) {
                write_failed = 1;
                snprintf(flash_error, sizeof(flash_error), "Writing to %s failed: %.80s",
                         target_device_path, strerror(errno));
                (void)kill(child, SIGTERM);
                break;
            }
            written += (unsigned long long)n;
            progress_current_bytes = written;
            struct timespec rate_now;
            (void)clock_gettime(CLOCK_MONOTONIC, &rate_now);
            double rate_elapsed = (double)(rate_now.tv_sec - rate_at.tv_sec) +
                                  (double)(rate_now.tv_nsec - rate_at.tv_nsec) / 1000000000.0;
            if (rate_elapsed >= 0.25) {
                progress_speed_bytes_sec = (double)(written - rate_bytes) / rate_elapsed;
                rate_bytes = written;
                rate_at = rate_now;
                int rate_rows = 24, rate_cols = 80;
                if (terminal_size(&rate_rows, &rate_cols) == 0 &&
                    rate_rows >= 20 && rate_cols >= 50)
                    draw_progress_update(rate_rows, rate_cols);
            }
            int percent = (int)((written * 100ULL) / image_size);
            if (percent > 99) percent = 99;
            if (percent != progress_value) {
                progress_value = percent;
                int rows = 24, cols = 80;
                if (terminal_size(&rows, &cols) == 0 && rows >= 20 && cols >= 50)
                    draw_progress_update(rows, cols);
            }
        } else if (n == 0) {
            break;
        } else if (errno != EINTR) {
            write_failed = 1;
            snprintf(flash_error, sizeof(flash_error), "Image decompression stream failed");
            (void)kill(child, SIGTERM);
            break;
        }
    }
    free(buffer);
    close(pipefd[0]);

    int child_status = 0;
    while (waitpid(child, &child_status, 0) < 0 && errno == EINTR) { }
    if (!write_failed && (!WIFEXITED(child_status) || WEXITSTATUS(child_status) != 0)) {
        write_failed = 1;
        snprintf(flash_error, sizeof(flash_error), "Image decompression failed; xz may be missing or the image is corrupt");
    }
    if (!write_failed && written != image_size) {
        write_failed = 1;
        snprintf(flash_error, sizeof(flash_error), "Image write was incomplete (%llu of %llu bytes)",
                 written, image_size);
    }
    if (!write_failed && fsync(target_fd) != 0) {
        write_failed = 1;
        snprintf(flash_error, sizeof(flash_error), "Could not flush written data: %.100s", strerror(errno));
    }
    if (!write_failed) {
        (void)ioctl(target_fd, BLKFLSBUF, 0);
        progress_value = 100;
    }

    close(target_fd);
    return write_failed ? -1 : 0;
}

/* Read the compressed source a second time and compare its decompressed
 * bytes against the target device. This verifies the actual data written,
 * not merely that the write() calls succeeded. */
static int flash_verify_selected_image(void) {
    unsigned long long image_size = 0;
    unsigned long long target_size = 0;
    struct stat target_st;

    if (!downloaded_image_path[0] ||
        flash_get_uncompressed_size(downloaded_image_path, &image_size) != 0)
        return -1;

    if (stat(target_device_path, &target_st) != 0 || !S_ISBLK(target_st.st_mode)) {
        snprintf(flash_error, sizeof(flash_error), "Target device is no longer available");
        return -1;
    }
    if (flash_target_in_use(target_st.st_rdev)) return -1;

    int target_fd = open(target_device_path, O_RDONLY | O_CLOEXEC);
    if (target_fd < 0) {
        snprintf(flash_error, sizeof(flash_error), "Cannot read target %s: %.80s",
                 target_device_path, strerror(errno));
        return -1;
    }
    if (ioctl(target_fd, BLKGETSIZE64, &target_size) != 0 || image_size > target_size) {
        snprintf(flash_error, sizeof(flash_error), "Cannot determine target capacity for verification");
        close(target_fd);
        return -1;
    }

    int pipefd[2];
    if (pipe(pipefd) != 0) {
        snprintf(flash_error, sizeof(flash_error), "Cannot create verification decompression pipe");
        close(target_fd);
        return -1;
    }

    pid_t child = fork();
    if (child < 0) {
        close(pipefd[0]); close(pipefd[1]); close(target_fd);
        snprintf(flash_error, sizeof(flash_error), "Cannot start verification decompressor");
        return -1;
    }
    if (child == 0) {
        close(pipefd[0]);
        if (dup2(pipefd[1], STDOUT_FILENO) < 0) _exit(126);
        close(pipefd[1]);
        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) { (void)dup2(nullfd, STDERR_FILENO); close(nullfd); }
        execlp("xz", "xz", "--decompress", "--stdout", "--", downloaded_image_path, (char *)NULL);
        _exit(127);
    }

    close(pipefd[1]);
    unsigned char *expected = malloc(FLASH_IO_BUFFER);
    unsigned char *actual = malloc(FLASH_IO_BUFFER);
    if (!expected || !actual) {
        free(expected); free(actual);
        (void)kill(child, SIGTERM);
        close(pipefd[0]); close(target_fd);
        while (waitpid(child, NULL, 0) < 0 && errno == EINTR) { }
        snprintf(flash_error, sizeof(flash_error), "Not enough memory for readback verification");
        return -1;
    }

    progress_current_bytes = 0;
    progress_total_bytes = image_size;
    progress_target_bytes = target_size;
    progress_speed_bytes_sec = 0.0;
    progress_value = 0;
    struct timespec rate_at;
    (void)clock_gettime(CLOCK_MONOTONIC, &rate_at);
    unsigned long long rate_bytes = 0;
    unsigned long long verified = 0;
    int failed = 0;

    while (verified < image_size) {
        size_t wanted = (image_size - verified) > FLASH_IO_BUFFER
                      ? FLASH_IO_BUFFER : (size_t)(image_size - verified);
        ssize_t source_count;
        do {
            source_count = read(pipefd[0], expected, wanted);
        } while (source_count < 0 && errno == EINTR);

        if (source_count <= 0) {
            failed = 1;
            snprintf(flash_error, sizeof(flash_error), "Image ended early during verification");
            break;
        }

        size_t received = 0;
        while (received < (size_t)source_count) {
            ssize_t n = pread(target_fd, actual + received,
                              (size_t)source_count - received,
                              (off_t)(verified + received));
            if (n > 0) received += (size_t)n;
            else if (n < 0 && errno == EINTR) continue;
            else {
                failed = 1;
                snprintf(flash_error, sizeof(flash_error), "Readback failed at byte %llu: %.70s",
                         verified + received, n == 0 ? "unexpected end of device" : strerror(errno));
                break;
            }
        }
        if (failed) break;

        if (memcmp(expected, actual, (size_t)source_count) != 0) {
            size_t mismatch = 0;
            while (mismatch < (size_t)source_count &&
                   expected[mismatch] == actual[mismatch]) ++mismatch;
            failed = 1;
            snprintf(flash_error, sizeof(flash_error),
                     "Readback mismatch at byte %llu", verified + mismatch);
            break;
        }

        verified += (unsigned long long)source_count;
        progress_current_bytes = verified;
        int percent = (int)((verified * 100ULL) / image_size);
        if (percent > 100) percent = 100;
        progress_value = percent;

        struct timespec now;
        (void)clock_gettime(CLOCK_MONOTONIC, &now);
        double elapsed = (double)(now.tv_sec - rate_at.tv_sec) +
                         (double)(now.tv_nsec - rate_at.tv_nsec) / 1000000000.0;
        if (elapsed >= 0.25) {
            progress_speed_bytes_sec = (double)(verified - rate_bytes) / elapsed;
            rate_bytes = verified;
            rate_at = now;
        }
        int rows = 24, cols = 80;
        if (terminal_size(&rows, &cols) == 0 && rows >= 20 && cols >= 50)
            draw_progress_update(rows, cols);
    }

    free(expected);
    free(actual);
    close(pipefd[0]);

    int child_status = 0;
    while (waitpid(child, &child_status, 0) < 0 && errno == EINTR) { }
    if (!failed && (!WIFEXITED(child_status) || WEXITSTATUS(child_status) != 0)) {
        failed = 1;
        snprintf(flash_error, sizeof(flash_error), "Could not decompress image for verification");
    }
    if (!failed && verified != image_size) {
        failed = 1;
        snprintf(flash_error, sizeof(flash_error), "Verification incomplete (%llu of %llu bytes)",
                 verified, image_size);
    }

    close(target_fd);
    if (failed) return -1;

    progress_current_bytes = image_size;
    progress_total_bytes = image_size;
    progress_speed_bytes_sec = 0.0;
    progress_value = 100;
    return 0;
}

