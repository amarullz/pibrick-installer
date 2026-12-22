/* GitHub release listing and image asset discovery.
 * Included by installer_tui.c; do not compile this file separately.
 *
 * The Atom feed is used for release metadata. GitHub's expanded-assets page
 * is then queried for each selected release to discover its actual image and
 * checksum download URLs without using the rate-limited REST API.
 */

#define RELEASE_FEED_URL "https://github.com/amarullz/pibrick-os/releases.atom"
#define RELEASE_ASSET_PAGE_PREFIX "https://github.com/amarullz/pibrick-os/releases/expanded_assets/"
#define RELEASE_DOWNLOAD_PREFIX "https://github.com/amarullz/pibrick-os/releases/download/"
#define RELEASE_FEED_MAX_BYTES (1024U * 1024U)
#define RELEASE_ASSET_MAX_BYTES (2U * 1024U * 1024U)

static char *release_read_url(const char *url, size_t max_bytes, size_t *length) {
    char command[1600];
    int written = snprintf(command, sizeof(command),
        "curl -fsSL --connect-timeout 8 --max-time 30 '%s' 2>/dev/null", url);
    if (written <= 0 || (size_t)written >= sizeof(command)) return NULL;

    FILE *pipe = popen(command, "r");
    if (!pipe) return NULL;

    size_t capacity = 8192;
    if (capacity > max_bytes) capacity = max_bytes;
    size_t used = 0;
    char *data = malloc(capacity + 1);
    if (!data) {
        (void)pclose(pipe);
        return NULL;
    }

    for (;;) {
        if (used == capacity) {
            if (capacity >= max_bytes) {
                char discard[4096];
                while (fread(discard, 1, sizeof(discard), pipe) > 0) { }
                break;
            }
            size_t next = capacity * 2;
            if (next > max_bytes) next = max_bytes;
            char *grown = realloc(data, next + 1);
            if (!grown) {
                free(data);
                (void)pclose(pipe);
                return NULL;
            }
            data = grown;
            capacity = next;
        }

        size_t count = fread(data + used, 1, capacity - used, pipe);
        used += count;
        if (count == 0) break;
    }

    int status = pclose(pipe);
    if (status != 0 || used == 0) {
        free(data);
        return NULL;
    }

    data[used] = '\0';
    if (length) *length = used;
    return data;
}

static int release_valid_tag(const char *tag) {
    if (!tag || !*tag) return 0;
    for (const unsigned char *p = (const unsigned char *)tag; *p; ++p) {
        if (!( (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
               (*p >= '0' && *p <= '9') || *p == '.' || *p == '_' || *p == '-'))
            return 0;
    }
    return 1;
}

static const char *release_find_tag(const char *start, const char *end,
                                    const char *tag, size_t *value_length) {
    char opening[32];
    char closing[32];
    int open_len = snprintf(opening, sizeof(opening), "<%s>", tag);
    int close_len = snprintf(closing, sizeof(closing), "</%s>", tag);
    if (open_len <= 0 || close_len <= 0 ||
        (size_t)open_len >= sizeof(opening) ||
        (size_t)close_len >= sizeof(closing)) return NULL;

    const char *value = NULL;
    for (const char *p = start; p < end; ++p) {
        if ((size_t)(end - p) >= (size_t)open_len &&
            memcmp(p, opening, (size_t)open_len) == 0) {
            value = p + open_len;
            break;
        }
    }
    if (!value) return NULL;

    const char *finish = value;
    while (finish < end) {
        if ((size_t)(end - finish) >= (size_t)close_len &&
            memcmp(finish, closing, (size_t)close_len) == 0) break;
        ++finish;
    }
    if (finish >= end) return NULL;
    if (value_length) *value_length = (size_t)(finish - value);
    return value;
}

static void release_copy_xml_text(char *destination, size_t destination_size,
                                  const char *source, size_t source_length) {
    size_t out = 0;
    for (size_t i = 0; i < source_length && out + 1 < destination_size;) {
        unsigned char c = (unsigned char)source[i];
        if (c == '&') {
            const char *replacement = NULL;
            size_t consumed = 0;
            if (source_length - i >= 5 && memcmp(source + i, "&amp;", 5) == 0) {
                replacement = "&"; consumed = 5;
            } else if (source_length - i >= 4 && memcmp(source + i, "&lt;", 4) == 0) {
                replacement = "<"; consumed = 4;
            } else if (source_length - i >= 4 && memcmp(source + i, "&gt;", 4) == 0) {
                replacement = ">"; consumed = 4;
            } else if (source_length - i >= 6 && memcmp(source + i, "&quot;", 6) == 0) {
                replacement = "\""; consumed = 6;
            } else if (source_length - i >= 6 && memcmp(source + i, "&apos;", 6) == 0) {
                replacement = "'"; consumed = 6;
            }
            if (replacement) {
                destination[out++] = replacement[0];
                i += consumed;
                continue;
            }
        }
        if (c >= 32 && c != 127) destination[out++] = (char)c;
        ++i;
    }
    destination[out] = '\0';
}

static int release_extract_tag(const char *entry, const char *entry_end,
                               char *tag, size_t tag_size) {
    const char *cursor = entry;
    const char prefix[] = "https://github.com/amarullz/pibrick-os/releases/tag/";
    while (cursor < entry_end) {
        const char *link = strstr(cursor, "<link");
        if (!link || link >= entry_end) break;
        const char *link_end = memchr(link, '>', (size_t)(entry_end - link));
        if (!link_end) break;
        const char *href = strstr(link, "href=\"");
        if (href && href < link_end) {
            href += 6;
            if ((size_t)(link_end - href) >= sizeof(prefix) - 1 &&
                memcmp(href, prefix, sizeof(prefix) - 1) == 0) {
                const char *value = href + sizeof(prefix) - 1;
                const char *finish = value;
                while (finish < link_end && *finish != '"') ++finish;
                size_t n = (size_t)(finish - value);
                if (n == 0 || n >= tag_size) return 0;
                memcpy(tag, value, n);
                tag[n] = '\0';
                return release_valid_tag(tag);
            }
        }
        cursor = link_end + 1;
    }
    return 0;
}

static int release_parse_feed(const char *feed) {
    const char *cursor = feed;
    release_count = 0;

    while (release_count < MAX_ITEMS) {
        const char *entry = strstr(cursor, "<entry");
        if (!entry) break;
        const char *entry_end = strstr(entry, "</entry>");
        if (!entry_end) break;

        size_t title_length = 0;
        const char *title = release_find_tag(entry, entry_end, "title", &title_length);
        if (title && title_length > 0) {
            char version[64] = {0};
            char tag[128] = {0};
            release_copy_xml_text(version, sizeof(version), title, title_length);
            int valid_tag = release_extract_tag(entry, entry_end, tag, sizeof(tag));

            int duplicate = version[0] == '\0' || !valid_tag;
            for (int i = 0; i < release_count; ++i) {
                if (strcmp(release_versions[i], version) == 0) duplicate = 1;
            }

            if (!duplicate) {
                size_t updated_length = 0;
                const char *updated = release_find_tag(entry, entry_end,
                                                       "updated", &updated_length);
                char date[16] = {0};
                if (updated && updated_length >= 10)
                    release_copy_xml_text(date, sizeof(date), updated, 10);

                snprintf(release_versions[release_count],
                         sizeof(release_versions[release_count]), "%s", version);
                snprintf(release_tags[release_count],
                         sizeof(release_tags[release_count]), "%s", tag);
                if (release_count == 0) {
                    snprintf(release_labels[release_count],
                             sizeof(release_labels[release_count]),
                             "%.60s   Latest%s%.10s",
                             version, date[0] ? "  " : "", date);
                } else {
                    snprintf(release_labels[release_count],
                             sizeof(release_labels[release_count]),
                             "%.60s%s%.10s",
                             version, date[0] ? "   " : "", date);
                }
                menus[PAGE_RELEASE].items[release_count] = release_labels[release_count];
                ++release_count;
            }
        }
        cursor = entry_end + strlen("</entry>");
    }

    menus[PAGE_RELEASE].count = release_count;
    menus[PAGE_RELEASE].selected = 0;
    return release_count;
}

static int load_releases(void) {
    size_t feed_length = 0;
    char *feed = release_read_url(RELEASE_FEED_URL, RELEASE_FEED_MAX_BYTES, &feed_length);
    (void)feed_length;
    if (!feed) {
        release_count = 0;
        menus[PAGE_RELEASE].count = 0;
        return 0;
    }

    int count = release_parse_feed(feed);
    free(feed);
    return count;
}

static int release_copy_html_attribute(char *destination, size_t destination_size,
                                       const char *source, size_t source_length) {
    size_t out = 0;
    for (size_t i = 0; i < source_length && out + 1 < destination_size; ++i) {
        if (source[i] == '&' && source_length - i >= 5 &&
            memcmp(source + i, "&amp;", 5) == 0) {
            destination[out++] = '&';
            i += 4;
        } else {
            destination[out++] = source[i];
        }
    }
    destination[out] = '\0';
    return out > 0;
}

static int release_is_safe_filename(const char *filename) {
    if (!filename || !*filename) return 0;
    for (const unsigned char *p = (const unsigned char *)filename; *p; ++p) {
        if (!( (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
               (*p >= '0' && *p <= '9') || *p == '.' || *p == '_' ||
               *p == '-' || *p == '+')) return 0;
    }
    return 1;
}

static int release_asset_edition(const char *filename) {
    if (strncmp(filename, "pibrick-os-", 11) != 0) return -1;
    size_t length = strlen(filename);
    if (length < 8 || strcmp(filename + length - 7, ".img.xz") != 0) return -1;

    if (strstr(filename, "-gnome-")) return 0;
    if (strstr(filename, "-minimal-")) return 1;
    return -1;
}

/* Copy only complete strings. Silently truncating a release asset name or
 * URL could make the installer download the wrong or an unusable file. */
static int release_copy_string(char *destination, size_t destination_size,
                                const char *source) {
    if (!destination || !source || destination_size == 0) return 0;

    size_t length = strlen(source);
    if (length >= destination_size) {
        destination[0] = '\0';
        return 0;
    }

    memcpy(destination, source, length + 1);
    return 1;
}

/* Query the asset's HTTP metadata only. This sends a HEAD request and does
 * not download the image; GitHub's Atom feed itself does not include asset
 * byte sizes, so the release asset URL is used for Content-Length. */
static unsigned long long release_get_asset_size(const char *url) {
    char command[1600];
    int written = snprintf(command, sizeof(command),
        "curl -fsSLI --connect-timeout 8 --max-time 30 '%s' 2>/dev/null", url);
    if (written <= 0 || (size_t)written >= sizeof(command)) return 0;

    FILE *pipe = popen(command, "r");
    if (!pipe) return 0;

    unsigned long long size = 0;
    char line[512];
    while (fgets(line, sizeof(line), pipe)) {
        if (strncasecmp(line, "Content-Length:", 15) != 0) continue;
        char *value = line + 15;
        while (*value == ' ' || *value == '\t') ++value;
        char *end = NULL;
        unsigned long long parsed = strtoull(value, &end, 10);
        if (end != value) size = parsed;
    }
    (void)pclose(pipe);
    return size;
}

static void release_format_size(unsigned long long bytes, char *label,
                                size_t label_size) {
    if (!label || label_size == 0) return;
    label[0] = '\0';
    if (bytes == 0) return;

    const double mib = 1024.0 * 1024.0;
    const double gib = 1024.0 * mib;
    if ((double)bytes >= gib)
        snprintf(label, label_size, "%.1f GB", (double)bytes / gib);
    else
        snprintf(label, label_size, "%.0f MB", (double)bytes / mib);
}

static int release_parse_assets(const char *html, const char *tag) {
    char image_urls[2][1024] = {{0}};
    char image_names[2][256] = {{0}};
    char checksum_urls[2][1024] = {{0}};
    char checksum_names[2][272] = {{0}};

    const char *cursor = html;
    while ((cursor = strstr(cursor, "href=\"")) != NULL) {
        cursor += 6;
        const char *finish = strchr(cursor, '"');
        if (!finish) break;

        char href[1200];
        if (!release_copy_html_attribute(href, sizeof(href), cursor,
                                         (size_t)(finish - cursor))) {
            cursor = finish + 1;
            continue;
        }
        if (!strstr(href, "/releases/download/")) {
            cursor = finish + 1;
            continue;
        }

        const char *filename = strrchr(href, '/');
        filename = filename ? filename + 1 : href;
        if (!release_is_safe_filename(filename)) {
            cursor = finish + 1;
            continue;
        }

        int edition = release_asset_edition(filename);
        /* Accept only assets belonging to this repository's release page.
         * Build the download URL from trusted components rather than passing
         * arbitrary HTML href text to a shell command. */
        const char relative_prefix[] = "/amarullz/pibrick-os/releases/download/";
        const char absolute_prefix[] = "https://github.com/amarullz/pibrick-os/releases/download/";
        if (strncmp(href, relative_prefix, sizeof(relative_prefix) - 1) != 0 &&
            strncmp(href, absolute_prefix, sizeof(absolute_prefix) - 1) != 0) {
            cursor = finish + 1;
            continue;
        }
        char absolute_url[1024];
        int url_length = snprintf(absolute_url, sizeof(absolute_url),
                                  "%s%s/%s", RELEASE_DOWNLOAD_PREFIX,
                                  tag, filename);
        if (url_length <= 0 || (size_t)url_length >= sizeof(absolute_url)) {
            cursor = finish + 1;
            continue;
        }

        if (edition >= 0 && !image_urls[edition][0]) {
            if (!release_copy_string(image_names[edition],
                                     sizeof(image_names[edition]), filename) ||
                !release_copy_string(image_urls[edition],
                                     sizeof(image_urls[edition]), absolute_url)) {
                image_names[edition][0] = '\0';
                image_urls[edition][0] = '\0';
            }
        } else {
            size_t n = strlen(filename);
            const char suffix[] = ".img.xz.sha256";
            if (n > sizeof(suffix) - 1 &&
                strcmp(filename + n - (sizeof(suffix) - 1), suffix) == 0) {
                char image_name[256];
                size_t image_length = n - (sizeof(".sha256") - 1);
                if (image_length < sizeof(image_name)) {
                    memcpy(image_name, filename, image_length);
                    image_name[image_length] = '\0';
                    int image_edition = release_asset_edition(image_name);
                    if (image_edition >= 0 && !checksum_urls[image_edition][0]) {
                        if (!release_copy_string(checksum_names[image_edition],
                                                 sizeof(checksum_names[image_edition]), filename) ||
                            !release_copy_string(checksum_urls[image_edition],
                                                 sizeof(checksum_urls[image_edition]), absolute_url)) {
                            checksum_names[image_edition][0] = '\0';
                            checksum_urls[image_edition][0] = '\0';
                        }
                    }
                }
            }
        }
        cursor = finish + 1;
    }

    int available = 0;
    for (int i = 0; i < 2; ++i) {
        memset(&release_editions[i], 0, sizeof(release_editions[i]));
        if (!image_urls[i][0] || !checksum_urls[i][0]) continue;

        if (!release_copy_string(release_editions[i].image_filename,
                                 sizeof(release_editions[i].image_filename), image_names[i]) ||
            !release_copy_string(release_editions[i].image_url,
                                 sizeof(release_editions[i].image_url), image_urls[i]) ||
            !release_copy_string(release_editions[i].checksum_filename,
                                 sizeof(release_editions[i].checksum_filename), checksum_names[i]) ||
            !release_copy_string(release_editions[i].checksum_url,
                                 sizeof(release_editions[i].checksum_url), checksum_urls[i])) {
            memset(&release_editions[i], 0, sizeof(release_editions[i]));
            continue;
        }

        release_editions[i].image_size_bytes =
            release_get_asset_size(release_editions[i].image_url);
        release_format_size(release_editions[i].image_size_bytes,
                            release_editions[i].image_size_label,
                            sizeof(release_editions[i].image_size_label));

        size_t checksum_length = 0;
        char *checksum_data = release_read_url(release_editions[i].checksum_url,
                                               4096, &checksum_length);
        if (checksum_data) {
            size_t digits = 0;
            while (digits < checksum_length && digits < 64 &&
                   ((checksum_data[digits] >= '0' && checksum_data[digits] <= '9') ||
                    (checksum_data[digits] >= 'a' && checksum_data[digits] <= 'f') ||
                    (checksum_data[digits] >= 'A' && checksum_data[digits] <= 'F'))) {
                release_editions[i].sha256[digits] = checksum_data[digits];
                ++digits;
            }
            release_editions[i].sha256[digits] = '\0';
            free(checksum_data);
            if (digits == 64) {
                release_editions[i].available = 1;
                ++available;
            }
        }
    }
    (void)tag;
    return available;
}

static int load_release_assets(int release_index) {
    if (release_index < 0 || release_index >= release_count) return -1;
    const char *tag = release_tags[release_index];
    if (!release_valid_tag(tag)) return -1;

    char url[512];
    int written = snprintf(url, sizeof(url), "%s%s",
                           RELEASE_ASSET_PAGE_PREFIX, tag);
    if (written <= 0 || (size_t)written >= sizeof(url)) return -1;

    size_t html_length = 0;
    char *html = release_read_url(url, RELEASE_ASSET_MAX_BYTES, &html_length);
    (void)html_length;
    if (!html) return -1;

    int available = release_parse_assets(html, tag);
    free(html);
    return available;
}
