/* Host save-file module. POSIX.1-2008 only; the Windows branch is an honest
   unexercised stub because no build lane compiles it. */

#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L

#include "save_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* ---- Pure helpers (platform independent) ------------------------------- */

uint32_t lynx_save_crc32(const void *data, size_t len)
{
    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    unsigned bit;

    if (bytes == NULL && len != 0u) {
        return 0u;
    }
    for (i = 0u; i < len; ++i) {
        crc ^= (uint32_t)bytes[i];
        for (bit = 0u; bit < 8u; ++bit) {
            uint32_t mask = 0u - (crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

bool lynx_save_payload_digest_usable(const uint8_t digest[LYNX_SAVE_KEY_BYTES])
{
    size_t i;

    if (digest == NULL) {
        return false;
    }
    for (i = 0u; i < LYNX_SAVE_KEY_BYTES; ++i) {
        if (digest[i] != 0u) {
            return true;
        }
    }
    return false;
}

bool lynx_save_directory_acceptable(bool is_directory, bool is_symlink,
                                    unsigned owner_uid, unsigned euid,
                                    unsigned mode)
{
    return is_directory && !is_symlink && owner_uid == euid &&
           (mode & 0777u) == 0700u;
}

bool lynx_save_file_acceptable(bool is_regular, bool is_symlink,
                               unsigned owner_uid, unsigned euid,
                               size_t size, size_t expected)
{
    return is_regular && !is_symlink && owner_uid == euid && size == expected;
}

#ifdef _WIN32

/* The Windows lane builds only the header test and never this module. This
   stub states that persistence is unavailable; it is not a build proof. */
lynx_save_status lynx_save_open(lynx_save *s, const char *save_dir,
                                const uint8_t key[LYNX_SAVE_KEY_BYTES],
                                uint8_t config, uint32_t data_len,
                                lynx_save_log_fn log, void *log_ctx)
{
    (void)save_dir;
    (void)key;
    (void)config;
    (void)data_len;
    if (s != NULL) {
        memset(s, 0, sizeof *s);
        s->log = log;
        s->log_ctx = log_ctx;
    }
    if (log != NULL) {
        log(log_ctx, "save persistence is not implemented on this platform");
    }
    return LYNX_SAVE_DISABLED;
}

lynx_save_status lynx_save_load(const lynx_save *s, uint8_t *out, size_t len)
{
    (void)s;
    (void)out;
    (void)len;
    return LYNX_SAVE_DISABLED;
}

lynx_save_status lynx_save_store(lynx_save *s, const uint8_t *bytes, size_t len)
{
    (void)bytes;
    (void)len;
    return s != NULL && s->enabled ? LYNX_SAVE_IO : LYNX_SAVE_DISABLED;
}

void lynx_save_close(lynx_save *s)
{
    if (s != NULL) {
        memset(s, 0, sizeof *s);
    }
}

#else /* POSIX */

static void put_u32le(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value & 0xFFu);
    out[1] = (uint8_t)((value >> 8) & 0xFFu);
    out[2] = (uint8_t)((value >> 16) & 0xFFu);
    out[3] = (uint8_t)((value >> 24) & 0xFFu);
}

static uint32_t get_u32le(const uint8_t *in)
{
    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) |
           ((uint32_t)in[2] << 16) | ((uint32_t)in[3] << 24);
}

static void key_hex(const uint8_t key[LYNX_SAVE_KEY_BYTES], char out[65])
{
    static const char digits[] = "0123456789abcdef";
    size_t i;

    for (i = 0u; i < LYNX_SAVE_KEY_BYTES; ++i) {
        out[2u * i] = digits[key[i] >> 4];
        out[2u * i + 1u] = digits[key[i] & 0x0Fu];
    }
    out[64] = '\0';
}

static void save_log(const lynx_save *s, const char *message)
{
    if (s != NULL && s->log != NULL) {
        s->log(s->log_ctx, message);
    }
}

static void log_failure_once(lynx_save *s, const char *message)
{
    if (!s->failure_logged) {
        save_log(s, message);
        s->failure_logged = true;
    }
}

/* The path is <save_dir>[/]lynxplosion/<64 hex>.lsv. Reserve the longer
   same-directory temporary as well (.<64 hex>.lsv.tmp.XXXXXX, 12 bytes more
   than the final name), so a directory that fits the final path can still
   create its temporary. Check the whole result before copying anything, so a
   truncation can never address a different directory. */
static bool path_fits(const char *save_dir, size_t dir_len)
{
    size_t separator = (dir_len > 0u && save_dir[dir_len - 1u] == '/') ? 0u : 1u;
    size_t need = dir_len + separator + 11u /* lynxplosion */ + 1u /* / */ +
                  1u /* . */ + 64u /* key hex */ + 9u /* .lsv.tmp. */ +
                  6u /* XXXXXX */ + 1u /* NUL */;

    return need <= LYNX_SAVE_PATH_MAX;
}

static void build_dir(lynx_save *s, const char *save_dir, size_t dir_len)
{
    bool slash = dir_len > 0u && save_dir[dir_len - 1u] == '/';

    memcpy(s->dir, save_dir, dir_len);
    if (slash) {
        memcpy(s->dir + dir_len, "lynxplosion", sizeof "lynxplosion");
    } else {
        s->dir[dir_len] = '/';
        memcpy(s->dir + dir_len + 1u, "lynxplosion", sizeof "lynxplosion");
    }
}

static void build_path(lynx_save *s)
{
    char hex[65];
    int written;

    key_hex(s->key, hex);
    written = snprintf(s->path, sizeof s->path, "%s/%s.lsv", s->dir, hex);
    if (written < 0 || (size_t)written >= sizeof s->path) {
        s->path[0] = '\0';
    }
}

/* The frontend directory is untrusted: require a real directory, not a
   symlink, owned by this process. No mode predicate and no access() pre-check,
   so a read-only parent genuinely fails at the later mkdir. */
static bool parent_acceptable(const char *save_dir)
{
    struct stat info;

    if (lstat(save_dir, &info) != 0) {
        return false;
    }
    return S_ISDIR(info.st_mode) && !S_ISLNK(info.st_mode) &&
           (unsigned)info.st_uid == (unsigned)geteuid();
}

/* Open the core-owned lynxplosion subdirectory and verify it through the
   descriptor. O_NOFOLLOW refuses a planted symlink before any fchmod, so a
   symlink target is never modified, and every later operation is relative to
   this descriptor, so a swapped intermediate directory cannot redirect it.
   With create, a missing directory is made and its mode is forced to 0700;
   without create, an existing directory must already be 0700. Returns -1 after
   logging exactly one line. */
static int open_directory_fd(lynx_save *s, bool create)
{
    struct stat info;
    unsigned euid = (unsigned)geteuid();
    int fd = open(s->dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);

    if (fd < 0 && create && errno == ENOENT) {
        if (mkdir(s->dir, (mode_t)0700) != 0 && errno != EEXIST) {
            save_log(s, "save directory cannot be created");
            return -1;
        }
        fd = open(s->dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    }
    if (fd < 0) {
        save_log(s, "save directory is not a usable directory");
        return -1;
    }
    if (fstat(fd, &info) != 0) {
        save_log(s, "save directory cannot be inspected");
        (void)close(fd);
        return -1;
    }
    if (!S_ISDIR(info.st_mode) || (unsigned)info.st_uid != euid) {
        save_log(s, "save directory is not a usable directory");
        (void)close(fd);
        return -1;
    }
    if (create && fchmod(fd, (mode_t)0700) != 0) {
        save_log(s, "save directory permissions cannot be set");
        (void)close(fd);
        return -1;
    }
    if (fstat(fd, &info) != 0 ||
        !lynx_save_directory_acceptable(S_ISDIR(info.st_mode) != 0, false,
                                        (unsigned)info.st_uid, euid,
                                        (unsigned)(info.st_mode & (mode_t)0777))) {
        save_log(s, "save directory is not a usable directory");
        (void)close(fd);
        return -1;
    }
    return fd;
}

static lynx_save_status resolve_directory(lynx_save *s, int *dir_fd)
{
    int fd = open_directory_fd(s, true);

    if (fd < 0) {
        return LYNX_SAVE_DISABLED;
    }
    *dir_fd = fd;
    return LYNX_SAVE_OK;
}

/* The final name, "<64 lowercase hex>.lsv". Fixed length, so it can never
   truncate. */
#define LYNX_SAVE_NAME_BYTES 128u

static void build_name(const lynx_save *s, char out[LYNX_SAVE_NAME_BYTES])
{
    char hex[65];

    key_hex(s->key, hex);
    (void)snprintf(out, LYNX_SAVE_NAME_BYTES, "%s.lsv", hex);
}

/* Create a unique temporary inside the already-verified directory. The name is
   relative to the descriptor, so a swapped path cannot redirect it; O_EXCL and
   O_NOFOLLOW refuse a pre-existing entry or a planted symlink. */
static int open_temporary(int dir_fd, const char *hex,
                          char name[LYNX_SAVE_NAME_BYTES])
{
    static unsigned serial;
    unsigned attempt;

    for (attempt = 0u; attempt < 32u; ++attempt) {
        int written = snprintf(name, LYNX_SAVE_NAME_BYTES, ".%s.lsv.tmp.%ld.%u",
                               hex, (long)getpid(), ++serial);
        int fd;

        if (written < 0 || (size_t)written >= LYNX_SAVE_NAME_BYTES) {
            return -1;
        }
        fd = openat(dir_fd, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW |
                                     O_CLOEXEC, (mode_t)0600);
        if (fd >= 0) {
            return fd;
        }
        if (errno != EEXIST) {
            return -1;
        }
    }
    return -1;
}

/* fsync that retries an interrupted call; any other error is a real failure. */
static bool fsync_retry(int fd)
{
    while (fsync(fd) != 0) {
        if (errno != EINTR) {
            return false;
        }
    }
    return true;
}

static lynx_save_status read_existing(lynx_save *s, int dir_fd)
{
    uint8_t buffer[LYNX_SAVE_HEADER_BYTES + LYNX_SAVE_DATA_MAX];
    struct stat info;
    unsigned euid = (unsigned)geteuid();
    size_t expected = (size_t)LYNX_SAVE_HEADER_BYTES + (size_t)s->data_len;
    size_t got = 0u;
    char name[LYNX_SAVE_NAME_BYTES];
    int fd;

    build_name(s, name);
    /* O_NONBLOCK so a FIFO at the final path returns immediately and reaches
       the non-regular refusal below; it never blocks waiting for a writer. It
       has no effect on a regular file, and every non-regular file is refused
       by the fstat check. */
    fd = openat(dir_fd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        if (errno == ENOENT) {
            s->have_last = false;
            return LYNX_SAVE_OK;
        }
        save_log(s, "save file cannot be opened safely");
        return LYNX_SAVE_REFUSED;
    }
    if (fstat(fd, &info) != 0) {
        (void)close(fd);
        save_log(s, "save file cannot be inspected");
        return LYNX_SAVE_REFUSED;
    }
    if (info.st_size < 0 ||
        !lynx_save_file_acceptable(S_ISREG(info.st_mode) != 0, false,
                                   (unsigned)info.st_uid, euid,
                                   (size_t)info.st_size, expected)) {
        (void)close(fd);
        save_log(s, "save file is not an acceptable regular file");
        return LYNX_SAVE_REFUSED;
    }
    while (got < expected) {
        ssize_t count = read(fd, buffer + got, expected - got);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            (void)close(fd);
            save_log(s, "save file cannot be read");
            return LYNX_SAVE_REFUSED;
        }
        if (count == 0) {
            break;
        }
        got += (size_t)count;
    }
    if (got != expected) {
        (void)close(fd);
        save_log(s, "save file is truncated");
        return LYNX_SAVE_REFUSED;
    }
    {
        uint8_t extra = 0u;
        ssize_t count;
        do {
            count = read(fd, &extra, 1u);
        } while (count < 0 && errno == EINTR);
        if (count != 0) {
            (void)close(fd);
            save_log(s, "save file has trailing bytes");
            return LYNX_SAVE_REFUSED;
        }
    }
    if (close(fd) != 0) {
        save_log(s, "save file cannot be closed");
        return LYNX_SAVE_REFUSED;
    }
    /* Validate every header field and the CRC before copying any payload.
       A bad file keeps enabled true so a later store can replace it. */
    if (memcmp(buffer, "LYNXSAV1", 8u) != 0) {
        save_log(s, "save file magic mismatch");
        return LYNX_SAVE_REFUSED;
    }
    if (get_u32le(buffer + 8u) != LYNX_SAVE_VERSION) {
        save_log(s, "save file version mismatch");
        return LYNX_SAVE_REFUSED;
    }
    if (get_u32le(buffer + 12u) != (uint32_t)s->config) {
        save_log(s, "save file config mismatch");
        return LYNX_SAVE_REFUSED;
    }
    if (get_u32le(buffer + 16u) != s->data_len) {
        save_log(s, "save file length mismatch");
        return LYNX_SAVE_REFUSED;
    }
    if (memcmp(buffer + 20u, s->key, LYNX_SAVE_KEY_BYTES) != 0) {
        save_log(s, "save file key mismatch");
        return LYNX_SAVE_REFUSED;
    }
    if (get_u32le(buffer + LYNX_SAVE_PREFIX_BYTES + (size_t)s->data_len) !=
        lynx_save_crc32(buffer, LYNX_SAVE_PREFIX_BYTES + (size_t)s->data_len)) {
        save_log(s, "save file CRC mismatch");
        return LYNX_SAVE_REFUSED;
    }
    memcpy(s->last, buffer + LYNX_SAVE_PREFIX_BYTES, (size_t)s->data_len);
    s->have_last = true;
    return LYNX_SAVE_OK;
}

lynx_save_status lynx_save_open(lynx_save *s, const char *save_dir,
                                const uint8_t key[LYNX_SAVE_KEY_BYTES],
                                uint8_t config, uint32_t data_len,
                                lynx_save_log_fn log, void *log_ctx)
{
    size_t dir_len;
    lynx_save_status status;
    int dir_fd = -1;

    if (s == NULL) {
        return LYNX_SAVE_REFUSED;
    }
    lynx_save_close(s);
    s->log = log;
    s->log_ctx = log_ctx;

    if (key == NULL || (data_len != 128u && data_len != 512u && data_len != 2048u)) {
        return LYNX_SAVE_REFUSED;
    }
    memcpy(s->key, key, LYNX_SAVE_KEY_BYTES);
    s->config = config;
    s->data_len = data_len;

    if (save_dir == NULL || save_dir[0] == '\0') {
        save_log(s, "save directory is not configured");
        return LYNX_SAVE_DISABLED;
    }
    dir_len = strnlen(save_dir, LYNX_SAVE_PATH_MAX);
    if (dir_len >= LYNX_SAVE_PATH_MAX || !path_fits(save_dir, dir_len)) {
        save_log(s, "save directory path is too long");
        return LYNX_SAVE_DISABLED;
    }
    build_dir(s, save_dir, dir_len);
    build_path(s);
    s->enabled = true;

    if (!parent_acceptable(save_dir)) {
        save_log(s, "save directory is missing or not usable");
        s->enabled = false;
        return LYNX_SAVE_DISABLED;
    }
    status = resolve_directory(s, &dir_fd);
    if (status != LYNX_SAVE_OK) {
        s->enabled = false;
        return status;
    }
    status = read_existing(s, dir_fd);
    (void)close(dir_fd);
    return status;
}

lynx_save_status lynx_save_load(const lynx_save *s, uint8_t *out, size_t len)
{
    if (s == NULL || out == NULL) {
        return LYNX_SAVE_REFUSED;
    }
    if (!s->enabled || !s->have_last) {
        return LYNX_SAVE_DISABLED;
    }
    if (len != (size_t)s->data_len) {
        return LYNX_SAVE_REFUSED;
    }
    memcpy(out, s->last, len);
    return LYNX_SAVE_OK;
}

lynx_save_status lynx_save_store(lynx_save *s, const uint8_t *bytes, size_t len)
{
    uint8_t file[LYNX_SAVE_HEADER_BYTES + LYNX_SAVE_DATA_MAX];
    char hex[65];
    char name[LYNX_SAVE_NAME_BYTES];
    char temporary[LYNX_SAVE_NAME_BYTES];
    size_t total;
    size_t offset;
    bool failed = false;
    int dir_fd;
    int fd;

    if (s == NULL) {
        return LYNX_SAVE_REFUSED;
    }
    if (!s->enabled) {
        return LYNX_SAVE_DISABLED;
    }
    if (bytes == NULL || len != (size_t)s->data_len) {
        return LYNX_SAVE_REFUSED;
    }
    if (s->have_last && len == (size_t)s->data_len &&
        memcmp(s->last, bytes, len) == 0) {
        return LYNX_SAVE_OK;
    }

    total = (size_t)LYNX_SAVE_HEADER_BYTES + len;
    memcpy(file, "LYNXSAV1", 8u);
    put_u32le(file + 8, LYNX_SAVE_VERSION);
    put_u32le(file + 12, (uint32_t)s->config);
    put_u32le(file + 16, s->data_len);
    memcpy(file + 20, s->key, LYNX_SAVE_KEY_BYTES);
    memcpy(file + LYNX_SAVE_PREFIX_BYTES, bytes, len);
    put_u32le(file + LYNX_SAVE_PREFIX_BYTES + len,
              lynx_save_crc32(file, LYNX_SAVE_PREFIX_BYTES + len));

    /* Re-open and re-verify the core-owned directory for this write, then
       operate only through its descriptor: a swapped intermediate directory
       cannot redirect the temporary or the rename. */
    dir_fd = open_directory_fd(s, false);
    if (dir_fd < 0) {
        return LYNX_SAVE_IO;
    }
    key_hex(s->key, hex);
    build_name(s, name);
    fd = open_temporary(dir_fd, hex, temporary);
    if (fd < 0) {
        (void)close(dir_fd);
        log_failure_once(s, "save temporary file cannot be created");
        return LYNX_SAVE_IO;
    }
    if (fchmod(fd, (mode_t)(S_IRUSR | S_IWUSR)) != 0) {
        failed = true;
    }
    offset = 0u;
    while (!failed && offset < total) {
        ssize_t count = write(fd, file + offset, total - offset);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            failed = true;
            break;
        }
        if (count == 0) {
            failed = true;
            break;
        }
        offset += (size_t)count;
    }
    if (!failed && !fsync_retry(fd)) {
        failed = true;
    }
    if (close(fd) != 0) {
        failed = true;
    }
    if (!failed && renameat(dir_fd, temporary, dir_fd, name) != 0) {
        failed = true;
    }
    if (failed) {
        (void)unlinkat(dir_fd, temporary, 0);
        (void)close(dir_fd);
        log_failure_once(s, "save file write failed");
        return LYNX_SAVE_IO;
    }
    (void)fsync_retry(dir_fd); /* EINVAL/ENOTSUP means unsupported */
    (void)close(dir_fd);
    memcpy(s->last, bytes, len);
    s->have_last = true;
    s->failure_logged = false;
    return LYNX_SAVE_OK;
}

void lynx_save_close(lynx_save *s)
{
    if (s != NULL) {
        memset(s, 0, sizeof *s);
    }
}

#endif /* _WIN32 */
