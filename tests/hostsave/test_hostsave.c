/* Host save-file unit tests. One executable, one case per CTest entry:
   `lynx-test-hostsave <case> <work-dir>`. An unknown case exits 2, so a typo in
   tests.cmake fails instead of passing.

   Every case creates its work directory under the configured scratch tree and
   removes it on success, so no .lsv or temporary file can reach the artifact
   scan. */

#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "check.h"
#include "save_file.h"

/* ---- Log capture -------------------------------------------------------- */

typedef struct test_log {
    int count;
    char last[256];
} test_log;

static void log_capture(void *ctx, const char *message)
{
    test_log *log = (test_log *)ctx;

    log->count++;
    if (message != NULL) {
        (void)snprintf(log->last, sizeof log->last, "%s", message);
    }
}

/* ---- Filesystem helpers ------------------------------------------------- */

static void fill_key(uint8_t key[LYNX_SAVE_KEY_BYTES], uint8_t seed)
{
    size_t i;

    for (i = 0u; i < LYNX_SAVE_KEY_BYTES; ++i) {
        key[i] = (uint8_t)(seed + 7u * (uint8_t)i);
    }
}

static void fill_payload(uint8_t *bytes, size_t len, uint8_t seed)
{
    size_t i;

    for (i = 0u; i < len; ++i) {
        bytes[i] = (uint8_t)(seed + 3u * (uint8_t)i);
    }
}

static void test_key_hex(const uint8_t key[LYNX_SAVE_KEY_BYTES], char out[65])
{
    static const char digits[] = "0123456789abcdef";
    size_t i;

    for (i = 0u; i < LYNX_SAVE_KEY_BYTES; ++i) {
        out[2u * i] = digits[key[i] >> 4];
        out[2u * i + 1u] = digits[key[i] & 0x0Fu];
    }
    out[64] = '\0';
}

static bool make_dir(const char *path, unsigned mode)
{
    return mkdir(path, (mode_t)mode) == 0;
}

/* Create every missing component of path at 0700. The scratch tree may not
   exist yet when a case runs. */
static bool make_dirs(const char *path)
{
    char buffer[LYNX_SAVE_PATH_MAX];
    size_t len = strlen(path);
    size_t i;

    if (len == 0u || len >= sizeof buffer) {
        return false;
    }
    memcpy(buffer, path, len + 1u);
    for (i = 1u; i < len; ++i) {
        if (buffer[i] == '/') {
            buffer[i] = '\0';
            if (mkdir(buffer, (mode_t)0700) != 0 && errno != EEXIST) {
                return false;
            }
            buffer[i] = '/';
        }
    }
    if (mkdir(buffer, (mode_t)0700) != 0 && errno != EEXIST) {
        return false;
    }
    return true;
}

static bool remove_tree(const char *path)
{
    struct stat info;

    if (lstat(path, &info) != 0) {
        return errno == ENOENT;
    }
    if (S_ISDIR(info.st_mode) && !S_ISLNK(info.st_mode)) {
        DIR *directory = opendir(path);
        struct dirent *entry;
        bool ok = true;

        if (directory == NULL) {
            return false;
        }
        while ((entry = readdir(directory)) != NULL) {
            char child[LYNX_SAVE_PATH_MAX];
            int written;

            if (strcmp(entry->d_name, ".") == 0 ||
                strcmp(entry->d_name, "..") == 0) {
                continue;
            }
            written = snprintf(child, sizeof child, "%s/%s", path, entry->d_name);
            if (written < 0 || (size_t)written >= sizeof child || !remove_tree(child)) {
                ok = false;
            }
        }
        if (closedir(directory) != 0) {
            ok = false;
        }
        if (ok && rmdir(path) != 0) {
            ok = false;
        }
        return ok;
    }
    return unlink(path) == 0;
}

static bool read_file(const char *path, uint8_t *out, size_t capacity, size_t *len)
{
    struct stat info;
    size_t got = 0u;
    int fd;

    if (lstat(path, &info) != 0 || info.st_size < 0 ||
        (size_t)info.st_size > capacity) {
        return false;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    while (got < (size_t)info.st_size) {
        ssize_t count = read(fd, out + got, (size_t)info.st_size - got);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            (void)close(fd);
            return false;
        }
        if (count == 0) {
            break;
        }
        got += (size_t)count;
    }
    (void)close(fd);
    *len = got;
    return got == (size_t)info.st_size;
}

static uint32_t read_u32le(const uint8_t *in)
{
    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) |
           ((uint32_t)in[2] << 16) | ((uint32_t)in[3] << 24);
}

static void expected_path(char out[LYNX_SAVE_PATH_MAX], const char *saves,
                          const uint8_t key[LYNX_SAVE_KEY_BYTES])
{
    char hex[65];
    int written;

    test_key_hex(key, hex);
    written = snprintf(out, LYNX_SAVE_PATH_MAX, "%s/lynxplosion/%s.lsv", saves, hex);
    if (written < 0 || (size_t)written >= LYNX_SAVE_PATH_MAX) {
        out[0] = '\0';
    }
}

static bool path_exists(const char *path)
{
    struct stat info;

    return lstat(path, &info) == 0;
}

/* ---- Cases -------------------------------------------------------------- */

static void case_format(const char *work)
{
    char saves[LYNX_SAVE_PATH_MAX];
    char path[LYNX_SAVE_PATH_MAX];
    uint8_t key[LYNX_SAVE_KEY_BYTES];
    uint8_t payload[128];
    uint8_t out[128];
    uint8_t file[LYNX_SAVE_HEADER_BYTES + 128];
    size_t file_len = 0u;
    struct stat info;
    test_log log = {0, {0}};
    test_log reload_log = {0, {0}};
    lynx_save state;
    lynx_save reloaded;
    int written;

    CHECK(remove_tree(work));
    CHECK(make_dirs(work));
    written = snprintf(saves, sizeof saves, "%s/saves", work);
    CHECK(written > 0 && (size_t)written < sizeof saves);
    CHECK(make_dir(saves, 0700u));

    fill_key(key, 11u);
    fill_payload(payload, sizeof payload, 5u);

    CHECK(lynx_save_open(&state, saves, key, 1u, 128u, log_capture, &log) == LYNX_SAVE_OK);
    CHECK(!state.have_last);
    CHECK(state.enabled);
    CHECK(log.count == 0);
    CHECK(lynx_save_store(&state, payload, sizeof payload) == LYNX_SAVE_OK);
    CHECK(log.count == 0);

    expected_path(path, saves, key);
    CHECK(path_exists(path));
    CHECK(stat(path, &info) == 0);
    CHECK_EQ_U64((unsigned long long)info.st_size,
                 (unsigned long long)(LYNX_SAVE_HEADER_BYTES + 128u));
    CHECK(read_file(path, file, sizeof file, &file_len));
    CHECK_EQ_U64(file_len, LYNX_SAVE_HEADER_BYTES + 128u);
    CHECK(memcmp(file, "LYNXSAV1", 8u) == 0);
    CHECK_EQ_U64(read_u32le(file + 8), LYNX_SAVE_VERSION);
    CHECK_EQ_U64(read_u32le(file + 12), 1u);
    CHECK_EQ_U64(read_u32le(file + 16), 128u);
    CHECK(memcmp(file + 20, key, LYNX_SAVE_KEY_BYTES) == 0);
    CHECK(memcmp(file + LYNX_SAVE_PREFIX_BYTES, payload, 128u) == 0);
    CHECK_EQ_U64(read_u32le(file + LYNX_SAVE_PREFIX_BYTES + 128u),
                 lynx_save_crc32(file, LYNX_SAVE_PREFIX_BYTES + 128u));
    CHECK_EQ_U64(lynx_save_crc32("123456789", 9u), 0xCBF43926u);
    lynx_save_close(&state);

    CHECK(lynx_save_open(&reloaded, saves, key, 1u, 128u, log_capture,
                         &reload_log) == LYNX_SAVE_OK);
    CHECK(reloaded.have_last);
    CHECK(reload_log.count == 0);
    CHECK(lynx_save_load(&reloaded, out, sizeof out) == LYNX_SAVE_OK);
    CHECK(memcmp(out, payload, sizeof payload) == 0);
    lynx_save_close(&reloaded);

    CHECK(remove_tree(work));
}

/* ---- Dispatch ----------------------------------------------------------- */

struct hostsave_case {
    const char *name;
    void (*run)(const char *work);
};

static const struct hostsave_case cases[] = {
    {"format", case_format},
};

int main(int argc, char **argv)
{
    size_t i;

    if (argc != 3) {
        fprintf(stderr, "usage: lynx-test-hostsave <case> <work-dir>\n");
        return 2;
    }
    for (i = 0u; i < sizeof cases / sizeof cases[0]; ++i) {
        if (strcmp(argv[1], cases[i].name) == 0) {
            cases[i].run(argv[2]);
            CHECK_DONE();
        }
    }
    fprintf(stderr, "lynx-test-hostsave: unknown case %s\n", argv[1]);
    return 2;
}
