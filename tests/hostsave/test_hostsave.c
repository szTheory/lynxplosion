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

static bool log_contains(const test_log *log, const char *needle)
{
    return strstr(log->last, needle) != NULL;
}

static void reset_log(test_log *log)
{
    log->count = 0;
    log->last[0] = '\0';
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

static bool write_file(const char *path, const uint8_t *bytes, size_t len)
{
    size_t offset = 0u;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, (mode_t)0600);

    if (fd < 0) {
        return false;
    }
    while (offset < len) {
        ssize_t count = write(fd, bytes + offset, len - offset);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            (void)close(fd);
            return false;
        }
        offset += (size_t)count;
    }
    return close(fd) == 0;
}

static unsigned file_mode(const char *path)
{
    struct stat info;

    if (lstat(path, &info) != 0) {
        return 0u;
    }
    return (unsigned)(info.st_mode & (mode_t)0777);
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

/* Number of same-directory temporary entries, or -1 when the directory cannot
   be read. A failed store must leave none behind. */
static int count_temporaries(const char *dir)
{
    DIR *directory = opendir(dir);
    struct dirent *entry;
    int count = 0;

    if (directory == NULL) {
        return -1;
    }
    while ((entry = readdir(directory)) != NULL) {
        if (strstr(entry->d_name, ".tmp.") != NULL) {
            count++;
        }
    }
    (void)closedir(directory);
    return count;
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

/* Overwrite the save file with bytes, open it, and assert a one-line refusal
   that leaves the output buffer untouched. A null reason skips the wording
   check (used for the exact-size refusal). */
static void expect_refusal(const char *saves,
                           const uint8_t key[LYNX_SAVE_KEY_BYTES],
                           const uint8_t *bytes, size_t len,
                           const char *reason, test_log *log)
{
    char path[LYNX_SAVE_PATH_MAX];
    uint8_t out[128];
    lynx_save state;
    size_t i;
    bool untouched = true;

    expected_path(path, saves, key);
    CHECK(write_file(path, bytes, len));
    reset_log(log);
    CHECK(lynx_save_open(&state, saves, key, 1u, 128u, log_capture, log) ==
          LYNX_SAVE_REFUSED);
    CHECK(log->count == 1);
    if (reason != NULL) {
        CHECK(log_contains(log, reason));
    }
    CHECK(!state.have_last);
    CHECK(state.enabled);
    memset(out, 0xAA, sizeof out);
    CHECK(lynx_save_load(&state, out, sizeof out) == LYNX_SAVE_DISABLED);
    for (i = 0u; i < sizeof out; ++i) {
        if (out[i] != 0xAAu) {
            untouched = false;
        }
    }
    CHECK(untouched);
    lynx_save_close(&state);
}

static void case_refusal(const char *work)
{
    char saves[LYNX_SAVE_PATH_MAX];
    char path[LYNX_SAVE_PATH_MAX];
    uint8_t key[LYNX_SAVE_KEY_BYTES];
    uint8_t payload[128];
    uint8_t valid[LYNX_SAVE_HEADER_BYTES + 128];
    uint8_t mutated[LYNX_SAVE_HEADER_BYTES + 128];
    size_t valid_len = 0u;
    test_log log = {0, {0}};
    lynx_save state;
    int written;

    CHECK(remove_tree(work));
    CHECK(make_dirs(work));
    written = snprintf(saves, sizeof saves, "%s/saves", work);
    CHECK(written > 0 && (size_t)written < sizeof saves);
    CHECK(make_dir(saves, 0700u));
    fill_key(key, 21u);
    fill_payload(payload, sizeof payload, 9u);

    CHECK(lynx_save_open(&state, saves, key, 1u, 128u, log_capture, &log) == LYNX_SAVE_OK);
    CHECK(lynx_save_store(&state, payload, sizeof payload) == LYNX_SAVE_OK);
    lynx_save_close(&state);
    expected_path(path, saves, key);
    CHECK(read_file(path, valid, sizeof valid, &valid_len));
    CHECK_EQ_U64(valid_len, LYNX_SAVE_HEADER_BYTES + 128u);

    /* One byte short is refused by the exact-size check. */
    expect_refusal(saves, key, valid, valid_len - 1u, NULL, &log);

    memcpy(mutated, valid, valid_len);
    mutated[0] = (uint8_t)'X';
    expect_refusal(saves, key, mutated, valid_len, "magic", &log);

    memcpy(mutated, valid, valid_len);
    mutated[8] = 2u;
    expect_refusal(saves, key, mutated, valid_len, "version", &log);

    memcpy(mutated, valid, valid_len);
    mutated[12] = 2u;
    expect_refusal(saves, key, mutated, valid_len, "config", &log);

    memcpy(mutated, valid, valid_len);
    mutated[16] = 0u;
    mutated[17] = 2u; /* header claims 512 while the request is 128 */
    expect_refusal(saves, key, mutated, valid_len, "length", &log);

    memcpy(mutated, valid, valid_len);
    mutated[20] = (uint8_t)(mutated[20] ^ 0xFFu);
    expect_refusal(saves, key, mutated, valid_len, "key", &log);

    memcpy(mutated, valid, valid_len);
    mutated[LYNX_SAVE_PREFIX_BYTES] =
        (uint8_t)(mutated[LYNX_SAVE_PREFIX_BYTES] ^ 0x01u);
    expect_refusal(saves, key, mutated, valid_len, "CRC", &log);

    /* A missing file is a clean zeroed start with no log line. */
    CHECK(unlink(path) == 0);
    reset_log(&log);
    CHECK(lynx_save_open(&state, saves, key, 1u, 128u, log_capture, &log) == LYNX_SAVE_OK);
    CHECK(!state.have_last);
    CHECK(state.enabled);
    CHECK(log.count == 0);
    lynx_save_close(&state);

    /* The file predicate rejects each hostile shape. */
    CHECK(lynx_save_file_acceptable(true, false, 1000u, 1000u, 184u, 184u));
    CHECK(!lynx_save_file_acceptable(true, false, 1000u, 1001u, 184u, 184u));
    CHECK(!lynx_save_file_acceptable(true, true, 1000u, 1000u, 184u, 184u));
    CHECK(!lynx_save_file_acceptable(false, false, 1000u, 1000u, 184u, 184u));
    CHECK(!lynx_save_file_acceptable(true, false, 1000u, 1000u, 183u, 184u));

    CHECK(remove_tree(work));
}

static void case_key(const char *work)
{
    uint8_t zero[LYNX_SAVE_KEY_BYTES] = {0};
    uint8_t nonzero[LYNX_SAVE_KEY_BYTES] = {0};

    (void)work;
    CHECK(!lynx_save_payload_digest_usable(zero));
    nonzero[0] = 1u;
    CHECK(lynx_save_payload_digest_usable(nonzero));
    memset(nonzero, 0xFF, sizeof nonzero);
    CHECK(lynx_save_payload_digest_usable(nonzero));
    memset(nonzero, 0, sizeof nonzero);
    nonzero[LYNX_SAVE_KEY_BYTES - 1u] = 0x80u;
    CHECK(lynx_save_payload_digest_usable(nonzero));
}

static void case_disabled(const char *work)
{
    char parent[LYNX_SAVE_PATH_MAX];
    char sub[LYNX_SAVE_PATH_MAX];
    char target[LYNX_SAVE_PATH_MAX];
    char marker[LYNX_SAVE_PATH_MAX];
    char longdir[LYNX_SAVE_PATH_MAX + 64];
    uint8_t key[LYNX_SAVE_KEY_BYTES];
    uint8_t payload[128];
    uint8_t keep[8];
    size_t keep_len = 0u;
    test_log log = {0, {0}};
    lynx_save state;
    int written;

    CHECK(remove_tree(work));
    CHECK(make_dirs(work));
    fill_key(key, 31u);
    fill_payload(payload, sizeof payload, 13u);

    /* Null and empty directories disable persistence. */
    reset_log(&log);
    CHECK(lynx_save_open(&state, NULL, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_DISABLED);
    CHECK(log.count == 1);
    CHECK(!state.enabled);

    reset_log(&log);
    CHECK(lynx_save_open(&state, "", key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_DISABLED);
    CHECK(log.count == 1);
    CHECK(!state.enabled);

    /* A missing parent is never created. */
    written = snprintf(parent, sizeof parent, "%s/missing", work);
    CHECK(written > 0 && (size_t)written < sizeof parent);
    reset_log(&log);
    CHECK(lynx_save_open(&state, parent, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_DISABLED);
    CHECK(log.count == 1);
    CHECK(!state.enabled);
    CHECK(!path_exists(parent));

    /* A read-only parent makes mkdir fail; only the lynxplosion subdirectory
       would ever be created, and it is not. */
    written = snprintf(parent, sizeof parent, "%s/readonly", work);
    CHECK(written > 0 && (size_t)written < sizeof parent);
    CHECK(make_dir(parent, 0700u));
    CHECK(chmod(parent, (mode_t)0500) == 0);
    reset_log(&log);
    CHECK(lynx_save_open(&state, parent, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_DISABLED);
    CHECK(log.count == 1);
    CHECK(!state.enabled);
    written = snprintf(sub, sizeof sub, "%s/lynxplosion", parent);
    CHECK(written > 0 && (size_t)written < sizeof sub);
    CHECK(!path_exists(sub));
    CHECK(chmod(parent, (mode_t)0700) == 0);

    /* A planted symlink at lynxplosion/ is refused before any chmod, so the
       target's mode and contents are untouched. */
    written = snprintf(parent, sizeof parent, "%s/symparent", work);
    CHECK(written > 0 && (size_t)written < sizeof parent);
    CHECK(make_dir(parent, 0700u));
    written = snprintf(target, sizeof target, "%s/target", work);
    CHECK(written > 0 && (size_t)written < sizeof target);
    CHECK(make_dir(target, 0755u));
    /* Set the mode explicitly: mkdir is masked by the process umask, so the
       assertion below must not depend on the runner's umask. */
    CHECK(chmod(target, (mode_t)0755) == 0);
    written = snprintf(marker, sizeof marker, "%s/marker", target);
    CHECK(written > 0 && (size_t)written < sizeof marker);
    CHECK(write_file(marker, (const uint8_t *)"keep", 4u));
    written = snprintf(sub, sizeof sub, "%s/lynxplosion", parent);
    CHECK(written > 0 && (size_t)written < sizeof sub);
    CHECK(symlink(target, sub) == 0);
    reset_log(&log);
    CHECK(lynx_save_open(&state, parent, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_DISABLED);
    CHECK(log.count == 1);
    CHECK(!state.enabled);
    CHECK_EQ_U64(file_mode(target), 0755u);
    CHECK(read_file(marker, keep, sizeof keep, &keep_len));
    CHECK(keep_len == 4u && memcmp(keep, "keep", 4u) == 0);

    /* A non-directory lynxplosion entry is refused. */
    written = snprintf(parent, sizeof parent, "%s/fileparent", work);
    CHECK(written > 0 && (size_t)written < sizeof parent);
    CHECK(make_dir(parent, 0700u));
    written = snprintf(sub, sizeof sub, "%s/lynxplosion", parent);
    CHECK(written > 0 && (size_t)written < sizeof sub);
    CHECK(write_file(sub, (const uint8_t *)"x", 1u));
    reset_log(&log);
    CHECK(lynx_save_open(&state, parent, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_DISABLED);
    CHECK(log.count == 1);
    CHECK(!state.enabled);

    /* The path guard reserves lynxplosion/ and the longer temporary name
       (.<64 hex>.lsv.tmp.XXXXXX). Without a trailing separator the largest
       directory that fits is LYNX_SAVE_PATH_MAX - 94 = 4002 characters; it
       passes the length guard and is then refused for a missing parent, with
       dir and path built. One character more is refused as too long and
       nothing is copied. */
    memset(longdir, 'a', 4002u);
    longdir[4002] = '\0';
    reset_log(&log);
    CHECK(lynx_save_open(&state, longdir, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_DISABLED);
    CHECK(log.count == 1);
    CHECK(!log_contains(&log, "too long"));
    CHECK(!state.enabled);
    CHECK(state.dir[0] != '\0');
    CHECK(state.path[0] != '\0');

    memset(longdir, 'a', 4003u);
    longdir[4003] = '\0';
    reset_log(&log);
    CHECK(lynx_save_open(&state, longdir, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_DISABLED);
    CHECK(log.count == 1);
    CHECK(log_contains(&log, "too long"));
    CHECK(!state.enabled);
    CHECK(state.dir[0] == '\0');
    CHECK(state.path[0] == '\0');

    /* A trailing separator removes one byte from the requirement, so 4003
       characters still fit. */
    memset(longdir, 'a', 4003u);
    longdir[4002] = '/';
    longdir[4003] = '\0';
    reset_log(&log);
    CHECK(lynx_save_open(&state, longdir, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_DISABLED);
    CHECK(log.count == 1);
    CHECK(!log_contains(&log, "too long"));
    CHECK(!state.enabled);
    CHECK(state.dir[0] != '\0');
    CHECK(state.path[0] != '\0');

    /* A path longer than the buffer is refused before any copy. */
    memset(longdir, 'a', sizeof longdir - 1u);
    longdir[sizeof longdir - 1u] = '\0';
    reset_log(&log);
    CHECK(lynx_save_open(&state, longdir, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_DISABLED);
    CHECK(log.count == 1);
    CHECK(log_contains(&log, "too long"));
    CHECK(!state.enabled);
    CHECK(state.dir[0] == '\0');
    CHECK(state.path[0] == '\0');

    /* A store after a disabled open writes nothing and adds no log line. */
    written = snprintf(parent, sizeof parent, "%s/missing2", work);
    CHECK(written > 0 && (size_t)written < sizeof parent);
    reset_log(&log);
    CHECK(lynx_save_open(&state, parent, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_DISABLED);
    CHECK(log.count == 1);
    CHECK(lynx_save_store(&state, payload, sizeof payload) == LYNX_SAVE_DISABLED);
    CHECK(log.count == 1);

    /* The directory predicate rejects each hostile shape. */
    CHECK(lynx_save_directory_acceptable(true, false, 1000u, 1000u, 0700u));
    CHECK(!lynx_save_directory_acceptable(true, false, 1000u, 1001u, 0700u));
    CHECK(!lynx_save_directory_acceptable(true, true, 1000u, 1000u, 0700u));
    CHECK(!lynx_save_directory_acceptable(false, false, 1000u, 1000u, 0700u));
    CHECK(!lynx_save_directory_acceptable(true, false, 1000u, 1000u, 0755u));

    CHECK(remove_tree(work));
}

static void case_change(const char *work)
{
    char saves[LYNX_SAVE_PATH_MAX];
    char path[LYNX_SAVE_PATH_MAX];
    uint8_t key[LYNX_SAVE_KEY_BYTES];
    uint8_t first_payload[128];
    uint8_t second_payload[128];
    uint8_t first_file[LYNX_SAVE_HEADER_BYTES + 128];
    uint8_t second_file[LYNX_SAVE_HEADER_BYTES + 128];
    size_t first_len = 0u;
    size_t second_len = 0u;
    struct stat before;
    struct stat after;
    test_log log = {0, {0}};
    lynx_save state;
    int written;

    CHECK(remove_tree(work));
    CHECK(make_dirs(work));
    written = snprintf(saves, sizeof saves, "%s/saves", work);
    CHECK(written > 0 && (size_t)written < sizeof saves);
    CHECK(make_dir(saves, 0700u));
    fill_key(key, 41u);
    fill_payload(first_payload, sizeof first_payload, 3u);
    fill_payload(second_payload, sizeof second_payload, 77u);

    CHECK(lynx_save_open(&state, saves, key, 1u, 128u, log_capture, &log) == LYNX_SAVE_OK);
    CHECK(lynx_save_store(&state, first_payload, sizeof first_payload) == LYNX_SAVE_OK);
    expected_path(path, saves, key);
    CHECK(stat(path, &before) == 0);
    CHECK(read_file(path, first_file, sizeof first_file, &first_len));
    CHECK_EQ_U64(first_len, LYNX_SAVE_HEADER_BYTES + 128u);

    /* Identical bytes are a no-op: same inode, same bytes. */
    CHECK(lynx_save_store(&state, first_payload, sizeof first_payload) == LYNX_SAVE_OK);
    CHECK(stat(path, &after) == 0);
    CHECK(after.st_ino == before.st_ino);
    CHECK(read_file(path, second_file, sizeof second_file, &second_len));
    CHECK(second_len == first_len);
    CHECK(memcmp(second_file, first_file, first_len) == 0);

    /* Changed bytes publish a new file. */
    CHECK(lynx_save_store(&state, second_payload, sizeof second_payload) == LYNX_SAVE_OK);
    CHECK(stat(path, &after) == 0);
    CHECK(after.st_ino != before.st_ino);
    CHECK(read_file(path, second_file, sizeof second_file, &second_len));
    CHECK(second_len == first_len);
    CHECK(memcmp(second_file + LYNX_SAVE_PREFIX_BYTES, second_payload,
                 sizeof second_payload) == 0);
    CHECK(log.count == 0);
    lynx_save_close(&state);

    CHECK(remove_tree(work));
}

static void case_atomic(const char *work)
{
    char saves[LYNX_SAVE_PATH_MAX];
    char dir[LYNX_SAVE_PATH_MAX];
    char path[LYNX_SAVE_PATH_MAX];
    char other_path[LYNX_SAVE_PATH_MAX];
    uint8_t key[LYNX_SAVE_KEY_BYTES];
    uint8_t other_key[LYNX_SAVE_KEY_BYTES];
    uint8_t first_payload[128];
    uint8_t second_payload[128];
    uint8_t before_file[LYNX_SAVE_HEADER_BYTES + 128];
    uint8_t after_file[LYNX_SAVE_HEADER_BYTES + 128];
    size_t before_len = 0u;
    size_t after_len = 0u;
    struct stat info;
    test_log log = {0, {0}};
    lynx_save state;
    int written;

    if (geteuid() == 0) {
        fprintf(stderr, "hostsave.atomic: requires a non-root effective uid\n");
        check_failures++;
        return;
    }

    CHECK(remove_tree(work));
    CHECK(make_dirs(work));
    written = snprintf(saves, sizeof saves, "%s/saves", work);
    CHECK(written > 0 && (size_t)written < sizeof saves);
    CHECK(make_dir(saves, 0700u));
    written = snprintf(dir, sizeof dir, "%s/lynxplosion", saves);
    CHECK(written > 0 && (size_t)written < sizeof dir);
    fill_key(key, 51u);
    fill_key(other_key, 52u);
    fill_payload(first_payload, sizeof first_payload, 17u);
    fill_payload(second_payload, sizeof second_payload, 93u);

    /* Store one good file, then take the directory mode away. The store
       re-verifies the core-owned directory and refuses before creating a
       temporary, so the previous file stays byte-identical. */
    CHECK(lynx_save_open(&state, saves, key, 1u, 128u, log_capture, &log) == LYNX_SAVE_OK);
    CHECK(lynx_save_store(&state, first_payload, sizeof first_payload) == LYNX_SAVE_OK);
    expected_path(path, saves, key);
    CHECK(read_file(path, before_file, sizeof before_file, &before_len));
    CHECK_EQ_U64(before_len, LYNX_SAVE_HEADER_BYTES + 128u);
    CHECK(chmod(dir, (mode_t)0500) == 0);

    reset_log(&log);
    CHECK(lynx_save_store(&state, second_payload, sizeof second_payload) == LYNX_SAVE_IO);
    CHECK(log.count == 1);
    CHECK(read_file(path, after_file, sizeof after_file, &after_len));
    CHECK(after_len == before_len);
    CHECK(memcmp(after_file, before_file, before_len) == 0);
    CHECK(count_temporaries(dir) == 0);

    CHECK(chmod(dir, (mode_t)0700) == 0);
    lynx_save_close(&state);

    /* A temporary is really created and the rename fails: a directory sits at
       the other key's final path. The failed store removes its temporary and
       leaves both the planted directory and the first key's good file intact. */
    expected_path(other_path, saves, other_key);
    CHECK(make_dir(other_path, 0700u));
    reset_log(&log);
    CHECK(lynx_save_open(&state, saves, other_key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_REFUSED);
    CHECK(log.count == 1);
    CHECK(state.enabled);
    CHECK(!state.have_last);

    reset_log(&log);
    CHECK(lynx_save_store(&state, second_payload, sizeof second_payload) == LYNX_SAVE_IO);
    CHECK(log.count == 1);
    CHECK(count_temporaries(dir) == 0);
    CHECK(lstat(other_path, &info) == 0);
    CHECK(S_ISDIR(info.st_mode));
    CHECK(read_file(path, after_file, sizeof after_file, &after_len));
    CHECK(after_len == before_len);
    CHECK(memcmp(after_file, before_file, before_len) == 0);
    lynx_save_close(&state);
    CHECK(rmdir(other_path) == 0);

    CHECK(remove_tree(work));
}

static void case_hardening(const char *work)
{
    char saves[LYNX_SAVE_PATH_MAX];
    char dir[LYNX_SAVE_PATH_MAX];
    char path[LYNX_SAVE_PATH_MAX];
    char target[LYNX_SAVE_PATH_MAX];
    uint8_t key[LYNX_SAVE_KEY_BYTES];
    uint8_t target_bytes[8];
    uint8_t oversized[2105];
    size_t target_len = 0u;
    test_log log = {0, {0}};
    lynx_save state;
    int written;

    CHECK(remove_tree(work));
    CHECK(make_dirs(work));
    written = snprintf(saves, sizeof saves, "%s/saves", work);
    CHECK(written > 0 && (size_t)written < sizeof saves);
    CHECK(make_dir(saves, 0700u));
    written = snprintf(dir, sizeof dir, "%s/lynxplosion", saves);
    CHECK(written > 0 && (size_t)written < sizeof dir);
    CHECK(make_dir(dir, 0700u));
    fill_key(key, 61u);
    expected_path(path, saves, key);

    /* A symlink at the final path is refused and its target is untouched. */
    written = snprintf(target, sizeof target, "%s/target", work);
    CHECK(written > 0 && (size_t)written < sizeof target);
    CHECK(write_file(target, (const uint8_t *)"keep", 4u));
    CHECK(symlink(target, path) == 0);
    reset_log(&log);
    CHECK(lynx_save_open(&state, saves, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_REFUSED);
    CHECK(log.count == 1);
    CHECK(!state.have_last);
    CHECK(state.enabled);
    CHECK(read_file(target, target_bytes, sizeof target_bytes, &target_len));
    CHECK(target_len == 4u && memcmp(target_bytes, "keep", 4u) == 0);
    lynx_save_close(&state);
    CHECK(unlink(path) == 0);

    /* A directory at the final path is refused as non-regular. */
    CHECK(make_dir(path, 0700u));
    reset_log(&log);
    CHECK(lynx_save_open(&state, saves, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_REFUSED);
    CHECK(log.count == 1);
    CHECK(!state.have_last);
    lynx_save_close(&state);
    CHECK(rmdir(path) == 0);

    /* A FIFO at the final path is refused promptly as non-regular. The
       non-blocking open is what makes this return instead of waiting for a
       writer; the case timeout guards a regression that blocks. */
    CHECK(mkfifo(path, (mode_t)0600) == 0);
    reset_log(&log);
    CHECK(lynx_save_open(&state, saves, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_REFUSED);
    CHECK(log.count == 1);
    CHECK(log_contains(&log, "regular file"));
    CHECK(!state.have_last);
    CHECK(state.enabled);
    lynx_save_close(&state);
    CHECK(unlink(path) == 0);

    /* An oversized regular file is refused before any read. */
    fill_payload(oversized, sizeof oversized, 1u);
    CHECK(write_file(path, oversized, sizeof oversized));
    reset_log(&log);
    CHECK(lynx_save_open(&state, saves, key, 1u, 128u, log_capture, &log) ==
          LYNX_SAVE_REFUSED);
    CHECK(log.count == 1);
    CHECK(!state.have_last);
    lynx_save_close(&state);
    CHECK(unlink(path) == 0);

    /* The pure file predicate accepts the valid combination and rejects each
       hostile one. */
    CHECK(lynx_save_file_acceptable(true, false, 1000u, 1000u, 184u, 184u));
    CHECK(!lynx_save_file_acceptable(true, false, 1000u, 1001u, 184u, 184u));
    CHECK(!lynx_save_file_acceptable(true, true, 1000u, 1000u, 184u, 184u));
    CHECK(!lynx_save_file_acceptable(false, false, 1000u, 1000u, 184u, 184u));
    CHECK(!lynx_save_file_acceptable(true, false, 1000u, 1000u, 2105u, 184u));

    CHECK(remove_tree(work));
}

static void case_modes(const char *work)
{
    char saves[LYNX_SAVE_PATH_MAX];
    char dir[LYNX_SAVE_PATH_MAX];
    char path[LYNX_SAVE_PATH_MAX];
    uint8_t key[LYNX_SAVE_KEY_BYTES];
    uint8_t payload[128];
    test_log log = {0, {0}};
    lynx_save state;
    int written;

    CHECK(remove_tree(work));
    CHECK(make_dirs(work));
    written = snprintf(saves, sizeof saves, "%s/saves", work);
    CHECK(written > 0 && (size_t)written < sizeof saves);
    /* 0755 proves the module forces the core-owned directory to 0700. */
    CHECK(make_dir(saves, 0755u));
    written = snprintf(dir, sizeof dir, "%s/lynxplosion", saves);
    CHECK(written > 0 && (size_t)written < sizeof dir);
    fill_key(key, 71u);
    fill_payload(payload, sizeof payload, 29u);

    CHECK(lynx_save_open(&state, saves, key, 1u, 128u, log_capture, &log) == LYNX_SAVE_OK);
    CHECK(lynx_save_store(&state, payload, sizeof payload) == LYNX_SAVE_OK);
    expected_path(path, saves, key);
    CHECK_EQ_U64(file_mode(dir), 0700u);
    CHECK_EQ_U64(file_mode(path), 0600u);
    CHECK(log.count == 0);
    lynx_save_close(&state);

    CHECK(remove_tree(work));
}

/* ---- Dispatch ----------------------------------------------------------- */

struct hostsave_case {
    const char *name;
    void (*run)(const char *work);
};

static const struct hostsave_case cases[] = {
    {"format", case_format},
    {"refusal", case_refusal},
    {"key", case_key},
    {"disabled", case_disabled},
    {"change", case_change},
    {"atomic", case_atomic},
    {"hardening", case_hardening},
    {"modes", case_modes},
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
