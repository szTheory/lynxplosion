/* Host save-file module: one versioned, CRC-checked on-disk format shared by
   the libretro adapter and the standalone runner. The core owns the EEPROM
   bytes and the save key; this module owns only the filesystem policy.

   The file layout is a 52-byte little-endian prefix, the payload, then a
   4-byte CRC-32/IEEE trailer over every preceding byte, so the fixed overhead
   is LYNX_SAVE_HEADER_BYTES (56) and the total is 56 + data_len.

   A refusal never changes the previous good file. A store publishes a new file
   atomically with a same-directory temporary and rename. */
#ifndef LYNX_SAVE_FILE_H
#define LYNX_SAVE_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LYNX_SAVE_HEADER_BYTES 56u
#define LYNX_SAVE_PREFIX_BYTES 52u
#define LYNX_SAVE_CRC_BYTES 4u
#define LYNX_SAVE_DATA_MAX 2048u
#define LYNX_SAVE_PATH_MAX 4096u
#define LYNX_SAVE_KEY_BYTES 32u
#define LYNX_SAVE_VERSION 1u

typedef enum lynx_save_status {
    LYNX_SAVE_OK = 0,
    LYNX_SAVE_DISABLED = 1,
    LYNX_SAVE_REFUSED = 2,
    LYNX_SAVE_IO = 3
} lynx_save_status;

/* Called at most once per refusal or failed write. The message is a static
   string naming the reason; it is never a formatted path. */
typedef void (*lynx_save_log_fn)(void *ctx, const char *message);

typedef struct lynx_save {
    char dir[LYNX_SAVE_PATH_MAX];
    char path[LYNX_SAVE_PATH_MAX];
    uint8_t key[LYNX_SAVE_KEY_BYTES];
    uint8_t config;
    uint32_t data_len;
    uint8_t last[LYNX_SAVE_DATA_MAX];
    bool enabled;
    bool have_last;
    bool failure_logged;
    lynx_save_log_fn log;
    void *log_ctx;
} lynx_save;

/* Resolve <save_dir>/lynxplosion/<64 lowercase hex of key>.lsv, create the
   core-owned subdirectory at 0700 when it is missing, and read an existing
   file. A missing file is not an error: LYNX_SAVE_OK with have_last false.
   A bad file is LYNX_SAVE_REFUSED with enabled still true so a later store can
   replace it. A missing, unwritable, symlinked or foreign-owned directory is
   LYNX_SAVE_DISABLED with enabled false. A null key, an unsupported data_len
   or a bad request is LYNX_SAVE_REFUSED. */
lynx_save_status lynx_save_open(lynx_save *s, const char *save_dir,
                                const uint8_t key[LYNX_SAVE_KEY_BYTES],
                                uint8_t config, uint32_t data_len,
                                lynx_save_log_fn log, void *log_ctx);

/* Copy the payload last read from disk. LYNX_SAVE_DISABLED when persistence is
   disabled or no file was loaded; LYNX_SAVE_REFUSED for a null pointer or a
   length that is not data_len. */
lynx_save_status lynx_save_load(const lynx_save *s, uint8_t *out, size_t len);

/* Publish bytes atomically when they differ from the bytes already on disk.
   Storing identical bytes is a no-op. LYNX_SAVE_DISABLED when the open was
   disabled; LYNX_SAVE_IO when the write fails, with the previous file left
   byte-identical and no temporary file behind. */
lynx_save_status lynx_save_store(lynx_save *s, const uint8_t *bytes, size_t len);

/* Full struct reset. */
void lynx_save_close(lynx_save *s);

/* CRC-32/IEEE (reflected polynomial 0xEDB88320, init and final xor
   0xFFFFFFFF). The known answer for "123456789" is 0xCBF43926. */
uint32_t lynx_save_crc32(const void *data, size_t len);

/* True when at least one of the 32 digest bytes is non-zero. An all-zero
   normalized payload digest is refused by the host before a key is used. */
bool lynx_save_payload_digest_usable(const uint8_t digest[LYNX_SAVE_KEY_BYTES]);

/* Pure policy predicates, shared by the real path and the tests. */
bool lynx_save_directory_acceptable(bool is_directory, bool is_symlink,
                                    unsigned owner_uid, unsigned euid,
                                    unsigned mode);
bool lynx_save_file_acceptable(bool is_regular, bool is_symlink,
                               unsigned owner_uid, unsigned euid,
                               size_t size, size_t expected);

#endif /* LYNX_SAVE_FILE_H */
