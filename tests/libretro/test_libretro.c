/* SPDX-License-Identifier: Apache-2.0 */
#include "libretro.h"
#include "lynxplosion_libretro_identity.h"
#include "save_file.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

enum {
    DIRECT_LNX_PAGE0 = 512,
    DIRECT_LNX_CAPACITY = DIRECT_LNX_PAGE0 * 256,
    DIRECT_LNX_LEN = 64 + DIRECT_LNX_CAPACITY,
    SHIM_LNX_PAGE0 = 1024,
    SHIM_LNX_DATA = 530,
    SHIM_LNX_LEN = 64 + SHIM_LNX_DATA,
    LARGE_LNX_PAGE0 = 2048,
    LARGE_LNX_CAPACITY = LARGE_LNX_PAGE0 * 256,
    CART_ROM_WINDOW = 512,
    CART_SNAPSHOT_SIZE = 81096,
    INPUT_LNX_PAGE0 = 512,
    INPUT_LNX_CAPACITY = INPUT_LNX_PAGE0 * 256,
    INPUT_LNX_LEN = 64 + INPUT_LNX_CAPACITY,
    /* Format 11: a 320-byte header, then the legacy payload whose RAM region
       starts at offset 32. $0400 is the byte the input probe writes. */
    SNAPSHOT_HEADER_BYTES = 320,
    SNAPSHOT_PAYLOAD_RAM_OFFSET = 32,
    GUEST_PAD_ADDRESS = 0x0400,
    SNAPSHOT_PAD_OFFSET = SNAPSHOT_HEADER_BYTES + SNAPSHOT_PAYLOAD_RAM_OFFSET +
                          GUEST_PAD_ADDRESS,
    TIMING_STABLE_LIMIT = 600,
    TIMING_PRE_FRAMES = 4,
    TIMING_WINDOW = 8,
    /* Measured intrinsic latency of the pinned av_probe fixture under the
       adapter's poll-at-top order: the press set before a retro_run call is
       reflected in that call's own presented frame, so the offset is zero. */
    AV_PROBE_PRESS_LATENCY_FRAMES = 0
};

/* The 12-byte minimal tier-A BLL: header 80 08, load address 0x0200, declared
   total length 12, BS93 marker, and two payload bytes. */
static const uint8_t minimal_bll[12] = {
    0x80, 0x08, 0x02, 0x00, 0x00, 0x0C, 'B', 'S', '9', '3', 0x80, 0xFE
};

/* The pinned 52-byte cc65 stage-1 signature, copied verbatim from
   core/shim_image.h. It is repeated locally rather than including that header,
   which also defines static image tables this test's -Werror set would reject
   as unused. */
static const uint8_t shim_pinned_signature[52] = {
    0xFF, 0xB6, 0xBB, 0x82, 0xD5, 0x9F, 0x48, 0xCF,
    0x23, 0x37, 0x8E, 0x07, 0x38, 0xF5, 0xB6, 0x30,
    0xD6, 0x2F, 0x12, 0x29, 0x9F, 0x43, 0x5B, 0x2E,
    0xF5, 0x66, 0x5C, 0xDB, 0x93, 0x1A, 0x78, 0x55,
    0x5E, 0xC9, 0x0D, 0x72, 0x1B, 0xE9, 0xD8, 0x4D,
    0x2F, 0xE4, 0x95, 0xC0, 0x4F, 0x7F, 0x1B, 0x66,
    0x8B, 0xA7, 0xFC, 0x21,
};

static unsigned video_calls;
static uint32_t last_video_hash;
static bool guest_stopped_logged;
static char last_log[512];
/* The frontend save directory answered to GET_SAVE_DIRECTORY. Null keeps every
   existing case on the no-persistence path. */
static const char *save_directory;
static unsigned save_log_lines;
static char last_save_log[512];
static const struct retro_input_descriptor *reported_descriptors;
static unsigned descriptor_calls;
static unsigned core_option_calls;
static bool press_a;

static void require(bool condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "libretro test: %s\n", message);
        exit(EXIT_FAILURE);
    }
}

/* A strict key = value reader for the committed .info. A non-comment line
   without '=', an empty key, an over-long key or value, or an unreadable file
   is a hard failure: the contract may not skip a malformed line silently.
   One pair of surrounding quotes is stripped from each value. */
enum {
    INFO_LINE_MAX = 512,
    INFO_KEY_MAX = 64,
    INFO_VALUE_MAX = 256,
    INFO_MAX_ENTRIES = 32,
};

struct info_entry {
    char key[INFO_KEY_MAX];
    char value[INFO_VALUE_MAX];
};

struct info_file {
    struct info_entry entries[INFO_MAX_ENTRIES];
    size_t count;
};

static char *trim_space(char *text)
{
    while (*text == ' ' || *text == '\t') {
        ++text;
    }
    size_t length = strlen(text);
    while (length > 0u && (text[length - 1u] == ' ' || text[length - 1u] == '\t')) {
        text[--length] = '\0';
    }
    return text;
}

static bool parse_info_file(const char *path, struct info_file *info)
{
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        fprintf(stderr, "info_contract: cannot open %s\n", path);
        return false;
    }
    char line[INFO_LINE_MAX];
    unsigned number = 0u;
    bool ok = true;
    while (ok && fgets(line, (int)sizeof line, file) != NULL) {
        ++number;
        size_t length = strlen(line);
        while (length > 0u &&
               (line[length - 1u] == '\n' || line[length - 1u] == '\r')) {
            line[--length] = '\0';
        }
        char *text = trim_space(line);
        if (*text == '\0' || *text == '#') {
            continue;
        }
        char *equals = strchr(text, '=');
        if (equals == NULL) {
            fprintf(stderr, "info_contract: malformed line %u (missing '=')\n", number);
            ok = false;
            break;
        }
        *equals = '\0';
        char *key = trim_space(text);
        char *value = trim_space(equals + 1);
        if (*key == '\0') {
            fprintf(stderr, "info_contract: malformed line %u (empty key)\n", number);
            ok = false;
            break;
        }
        const size_t value_length = strlen(value);
        if (value_length >= 2u && value[0] == '"' &&
            value[value_length - 1u] == '"') {
            value[value_length - 1u] = '\0';
            ++value;
        }
        if (strlen(key) >= INFO_KEY_MAX) {
            fprintf(stderr, "info_contract: line %u key is too long\n", number);
            ok = false;
            break;
        }
        if (strlen(value) >= INFO_VALUE_MAX) {
            fprintf(stderr, "info_contract: line %u value is too long\n", number);
            ok = false;
            break;
        }
        if (info->count >= INFO_MAX_ENTRIES) {
            fprintf(stderr, "info_contract: too many entries in %s\n", path);
            ok = false;
            break;
        }
        strcpy(info->entries[info->count].key, key);
        strcpy(info->entries[info->count].value, value);
        ++info->count;
    }
    if (ferror(file)) {
        fprintf(stderr, "info_contract: cannot read %s\n", path);
        ok = false;
    }
    fclose(file);
    return ok;
}

static const char *info_lookup(const struct info_file *info, const char *key)
{
    for (size_t i = 0; i < info->count; ++i) {
        if (strcmp(info->entries[i].key, key) == 0) {
            return info->entries[i].value;
        }
    }
    return NULL;
}

static const char *info_require(const struct info_file *info, const char *key)
{
    const char *value = info_lookup(info, key);
    if (value == NULL) {
        fprintf(stderr, "info_contract: missing required key %s\n", key);
        exit(EXIT_FAILURE);
    }
    return value;
}

static void log_printf(enum retro_log_level level, const char *fmt, ...)
{
    (void)level;
    va_list args;
    va_start(args, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, args);
    va_end(args);
    if (strstr(last_log, "guest stopped") != NULL) {
        guest_stopped_logged = true;
    }
    if (strstr(last_log, "Lynxplosion: save:") != NULL) {
        ++save_log_lines;
        memcpy(last_save_log, last_log, sizeof last_save_log);
    }
}

static retro_log_printf_t log_callback = log_printf;

/* The .info contract asserts the binary advertises no core options, so every
   command that would publish options or variables is counted. */
static bool is_core_options_command(unsigned command)
{
    switch (command) {
    case RETRO_ENVIRONMENT_SET_VARIABLES:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_INTL:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK:
        return true;
    default:
        return false;
    }
}

static bool environment(unsigned command, void *data)
{
    if (command == RETRO_ENVIRONMENT_SET_PIXEL_FORMAT) {
        return *(const enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_XRGB8888;
    }
    if (command == RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS) {
        reported_descriptors = data;
        ++descriptor_calls;
        return true;
    }
    if (is_core_options_command(command)) {
        ++core_option_calls;
        return false;
    }
    if (command == RETRO_ENVIRONMENT_GET_LOG_INTERFACE) {
        struct retro_log_callback *callback = data;
        callback->log = log_callback;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY) {
        if (save_directory == NULL) {
            return false;
        }
        *(const char **)data = save_directory;
        return true;
    }
    return false;
}

static void video(const void *data, unsigned width, unsigned height, size_t pitch)
{
    (void)width;
    uint32_t hash = UINT32_C(2166136261);
    if (data != NULL) {
        const uint8_t *bytes = data;
        for (size_t i = 0; i < (size_t)height * pitch; ++i) {
            hash = (hash ^ bytes[i]) * UINT32_C(16777619);
        }
    }
    last_video_hash = hash;
    ++video_calls;
}

static void poll_input(void) {}

static int16_t input_state_cb(unsigned port, unsigned device, unsigned index, unsigned id)
{
    (void)port;
    (void)device;
    (void)index;
    (void)id;
    return 0;
}

/* Reports A pressed on port 0 only when press_a is set. */
static int16_t input_state_pressed(unsigned port, unsigned device, unsigned index,
                                   unsigned id)
{
    return port == 0 && device == RETRO_DEVICE_JOYPAD && index == 0 &&
           id == RETRO_DEVICE_ID_JOYPAD_A && press_a;
}

static void adapter_init(void)
{
    retro_set_environment(environment);
    retro_set_video_refresh(video);
    retro_set_input_poll(poll_input);
    retro_set_input_state(input_state_cb);
    retro_init();
}

static uint8_t *read_file(const char *path, size_t *size_out)
{
    FILE *file = fopen(path, "rb");
    require(file != NULL, "cannot open the input-timing fixture");
    require(fseek(file, 0, SEEK_END) == 0, "cannot seek the input-timing fixture");
    const long end = ftell(file);
    require(end > 0, "cannot size the input-timing fixture");
    require(fseek(file, 0, SEEK_SET) == 0, "cannot rewind the input-timing fixture");
    const size_t size = (size_t)end;
    uint8_t *bytes = malloc(size);
    require(bytes != NULL, "cannot allocate the input-timing fixture");
    require(fread(bytes, 1, size, file) == size, "cannot read the input-timing fixture");
    require(fclose(file) == 0, "cannot close the input-timing fixture");
    *size_out = size;
    return bytes;
}

static bool is_hex_char(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

static bool has_hex64(const char *text, const char *label)
{
    const char *p = strstr(text, label);
    if (p == NULL) {
        return false;
    }
    p += strlen(label);
    for (size_t i = 0; i < 64u; ++i) {
        if (p[i] == '\0' || !is_hex_char(p[i])) {
            return false;
        }
    }
    return true;
}

static void write_lnx_header(uint8_t *image, unsigned page0)
{
    image[0] = 'L';
    image[1] = 'Y';
    image[2] = 'N';
    image[3] = 'X';
    image[4] = (uint8_t)(page0 & 0xFFu);
    image[5] = (uint8_t)((page0 >> 8) & 0xFFu);
    image[6] = 0x00u; /* page1: bank 1 absent */
    image[7] = 0x00u;
    image[8] = 0x01u; /* header version 1 */
    image[9] = 0x00u;
}

/* 64 + 131072 bytes: page0 512, page1 0, version 1. JMP $FE00 sits at the top
   of the top-512 window and the 0xFE00 vector at capacity0 - 4. */
static uint8_t *make_direct_lnx(void)
{
    uint8_t *image = calloc(DIRECT_LNX_LEN, 1u);
    if (image == NULL) {
        return NULL;
    }
    write_lnx_header(image, DIRECT_LNX_PAGE0);
    image[64u + DIRECT_LNX_CAPACITY - CART_ROM_WINDOW] = 0x4Cu;
    image[64u + DIRECT_LNX_CAPACITY - CART_ROM_WINDOW + 1u] = 0x00u;
    image[64u + DIRECT_LNX_CAPACITY - CART_ROM_WINDOW + 2u] = 0xFEu;
    image[64u + DIRECT_LNX_CAPACITY - 4u] = 0x00u;
    image[64u + DIRECT_LNX_CAPACITY - 3u] = 0xFEu;
    return image;
}

/* A direct .lnx whose guest is input-responsive: LDA $FCB0; STA $0400;
   JMP $FE06 in the top-512 window, with the 0xFE00 vector at capacity0 - 4.
   The guest stores the pad byte it read to RAM $0400, so the snapshot exposes
   the input path rather than a video hash. */
static uint8_t *make_input_lnx(void)
{
    static const uint8_t program[] = {
        0xADu, 0xB0u, 0xFCu, /* LDA $FCB0 */
        0x8Du, 0x00u, 0x04u, /* STA $0400 */
        0x4Cu, 0x06u, 0xFEu, /* JMP $FE06 */
    };
    uint8_t *image = calloc(INPUT_LNX_LEN, 1u);
    if (image == NULL) {
        return NULL;
    }
    write_lnx_header(image, INPUT_LNX_PAGE0);
    memcpy(image + 64u + INPUT_LNX_CAPACITY - CART_ROM_WINDOW, program,
           sizeof program);
    image[64u + INPUT_LNX_CAPACITY - 4u] = 0x00u;
    image[64u + INPUT_LNX_CAPACITY - 3u] = 0xFEu;
    return image;
}

/* 594 bytes: page0 1024, page1 0, version 1, 530 data bytes whose first 52
   are the pinned stage-1 signature. The top-512 window starts at 261632,
   beyond the data, so the direct loader returns LYNX_ERR_LNX_NO_ENTRY and the
   shim loader accepts. */
static uint8_t *make_shim_lnx(void)
{
    uint8_t *image = calloc(SHIM_LNX_LEN, 1u);
    if (image == NULL) {
        return NULL;
    }
    write_lnx_header(image, SHIM_LNX_PAGE0);
    memcpy(image + 64u, shim_pinned_signature, sizeof shim_pinned_signature);
    return image;
}

/* A .lnx of exactly total bytes: page0 2048, page1 0, version 1, JMP $FE00 at
   the top-512 window and the 0xFE00 vector at capacity0 - 4. */
static uint8_t *make_large_lnx(size_t total)
{
    uint8_t *image = calloc(total, 1u);
    if (image == NULL) {
        return NULL;
    }
    write_lnx_header(image, LARGE_LNX_PAGE0);
    const size_t capacity = (size_t)LARGE_LNX_CAPACITY;
    if (total >= 64u + capacity) {
        image[64u + capacity - CART_ROM_WINDOW] = 0x4Cu;
        image[64u + capacity - CART_ROM_WINDOW + 1u] = 0x00u;
        image[64u + capacity - CART_ROM_WINDOW + 2u] = 0xFEu;
        image[64u + capacity - 4u] = 0x00u;
        image[64u + capacity - 3u] = 0xFEu;
    }
    return image;
}

/* A BLL object of exactly len bytes with the given declared length and load
   address. The payload is zero-filled. */
static uint8_t *make_bll_object(size_t len, uint16_t declared, uint16_t load_addr)
{
    uint8_t *object = calloc(len, 1u);
    if (object == NULL) {
        return NULL;
    }
    object[0] = 0x80u;
    object[1] = 0x08u;
    object[2] = (uint8_t)(load_addr >> 8);
    object[3] = (uint8_t)(load_addr & 0xFFu);
    object[4] = (uint8_t)(declared >> 8);
    object[5] = (uint8_t)(declared & 0xFFu);
    memcpy(object + 6u, "BS93", 4u);
    return object;
}

static lynx_machine *open_machine(void)
{
    const size_t size = lynx_machine_size();
    const size_t align = lynx_machine_align();
    const size_t capacity = (size + align - 1u) / align * align;
    void *storage = aligned_alloc(align, capacity);
    require(storage != NULL, "allocate a test-owned machine");
    lynx_config config;
    lynx_config_default(&config);
    lynx_machine *m = NULL;
    require(lynx_machine_init(storage, size, &config, &m) == LYNX_OK,
            "initialize a test-owned machine");
    return m;
}

static void close_machine(lynx_machine *m)
{
    lynx_machine_deinit(m);
    free(m);
}

/* ---- Save-file evidence ---------------------------------------------------
   The adapter's save module copy lives hidden inside the shared library, so
   the test compiles host/save_file.c itself. A twin machine loads the same
   content with the same SUZY1/UART configuration the adapter uses; it supplies
   the identity-and-config key for reading the .lsv payload. */

struct save_twin {
    void *storage;
    lynx_machine *machine;
    uint8_t key[LYNX_SAVE_KEY_BYTES];
    uint8_t config;
    size_t len;
};

static void save_twin_open(struct save_twin *twin, const char *content_path)
{
    size_t size = 0u;
    uint8_t *bytes = read_file(content_path, &size);
    uint8_t probe[LYNX_SAVE_DATA_MAX];
    const size_t machine_size = lynx_machine_size();
    const size_t align = lynx_machine_align();
    const size_t capacity = (machine_size + align - 1u) / align * align;
    lynx_config config;
    lynx_machine_options options;

    memset(&options, 0, sizeof options);
    options.struct_size = (uint32_t)sizeof options;
    options.flags = LYNX_MACHINE_UART;
    lynx_config_default(&config);
    config.timing_policy = LYNX_TIMING_POLICY_SUZY1;
    twin->storage = aligned_alloc(align, capacity);
    require(twin->storage != NULL, "allocate the save twin");
    require(lynx_machine_init_ex(twin->storage, machine_size, &config, &options,
                                 &twin->machine) == LYNX_OK,
            "initialize the save twin");
    require(lynx_load_lnx_shim(twin->machine, bytes, size) == LYNX_OK,
            "load the save twin content");
    require(size > 60u, "the save content has no config byte");
    twin->config = bytes[60u];
    free(bytes);
    require(lynx_eeprom_key(twin->machine, twin->key) == LYNX_OK,
            "compute the save twin key");
    if (lynx_eeprom_save(twin->machine, twin->key, probe, 128u) == LYNX_OK) {
        twin->len = 128u;
    } else if (lynx_eeprom_save(twin->machine, twin->key, probe, 512u) == LYNX_OK) {
        twin->len = 512u;
    } else if (lynx_eeprom_save(twin->machine, twin->key, probe, 2048u) == LYNX_OK) {
        twin->len = 2048u;
    } else {
        twin->len = 0u;
    }
    require(twin->len != 0u, "the save content has no EEPROM device");
}

static void save_twin_close(struct save_twin *twin)
{
    lynx_machine_deinit(twin->machine);
    free(twin->storage);
    twin->machine = NULL;
    twin->storage = NULL;
}

static void read_save_payload(const struct save_twin *twin,
                              const char *directory, uint8_t *out, size_t len)
{
    lynx_save module;
    require(lynx_save_open(&module, directory, twin->key, twin->config,
                           (uint32_t)twin->len, NULL, NULL) == LYNX_SAVE_OK,
            "open the save file for reading");
    require(lynx_save_load(&module, out, len) == LYNX_SAVE_OK,
            "read the save payload");
    lynx_save_close(&module);
}

/* Writes a syntactically valid file and then flips one payload byte so the CRC
   no longer matches. The module must refuse it, and the unload flush must
   replace it with the zeroed device image. */
static void write_corrupt_save(const struct save_twin *twin,
                               const char *directory)
{
    static const char digits[] = "0123456789abcdef";
    uint8_t file[LYNX_SAVE_HEADER_BYTES + LYNX_SAVE_DATA_MAX];
    char key_hex[65];
    char subdir[LYNX_SAVE_PATH_MAX];
    char path[LYNX_SAVE_PATH_MAX];
    const size_t total = (size_t)LYNX_SAVE_HEADER_BYTES + twin->len;
    uint32_t crc;
    int written;
    FILE *out;

    for (size_t i = 0u; i < (size_t)LYNX_SAVE_KEY_BYTES; ++i) {
        key_hex[2u * i] = digits[twin->key[i] >> 4];
        key_hex[2u * i + 1u] = digits[twin->key[i] & 0x0Fu];
    }
    key_hex[64] = '\0';
    written = snprintf(subdir, sizeof subdir, "%s/lynxplosion", directory);
    require(written > 0 && (size_t)written < sizeof subdir,
            "the corrupt save subdirectory path does not fit");
    require(mkdir(subdir, (mode_t)0700) == 0 || errno == EEXIST,
            "create the corrupt save subdirectory");
    written = snprintf(path, sizeof path, "%s/%s.lsv", subdir, key_hex);
    require(written > 0 && (size_t)written < sizeof path,
            "the corrupt save path does not fit");

    memset(file, 0, total);
    memcpy(file, "LYNXSAV1", 8u);
    file[8] = (uint8_t)LYNX_SAVE_VERSION;
    file[12] = twin->config;
    file[16] = (uint8_t)(twin->len & 0xFFu);
    file[17] = (uint8_t)((twin->len >> 8) & 0xFFu);
    memcpy(file + 20u, twin->key, LYNX_SAVE_KEY_BYTES);
    crc = lynx_save_crc32(file, (size_t)LYNX_SAVE_PREFIX_BYTES + twin->len);
    file[LYNX_SAVE_PREFIX_BYTES + twin->len] = (uint8_t)(crc & 0xFFu);
    file[LYNX_SAVE_PREFIX_BYTES + twin->len + 1u] = (uint8_t)((crc >> 8) & 0xFFu);
    file[LYNX_SAVE_PREFIX_BYTES + twin->len + 2u] = (uint8_t)((crc >> 16) & 0xFFu);
    file[LYNX_SAVE_PREFIX_BYTES + twin->len + 3u] = (uint8_t)((crc >> 24) & 0xFFu);
    file[LYNX_SAVE_PREFIX_BYTES] ^= 0xFFu;

    out = fopen(path, "wb");
    require(out != NULL, "create the corrupt save file");
    require(fwrite(file, 1u, total, out) == total, "write the corrupt save file");
    require(fclose(out) == 0, "close the corrupt save file");
}

/* save_write <content> <save-dir>: load, run 30 frames, unload. The guest
   writes 0x1234 to EEPROM word 0, so the saved payload starts 0x34 0x12. */
static void case_save_write(const char *content_path, const char *directory)
{
    size_t size = 0u;
    uint8_t *bytes = read_file(content_path, &size);
    struct save_twin twin;
    uint8_t payload[LYNX_SAVE_DATA_MAX];
    struct retro_game_info game = {
        .path = content_path, .data = bytes, .size = size,
    };

    adapter_init();
    save_directory = directory;
    require(retro_load_game(&game), "adapter rejected the save content");
    for (unsigned i = 0; i < 30u; ++i) {
        retro_run();
    }
    retro_unload_game();
    free(bytes);

    save_twin_open(&twin, content_path);
    require(twin.len == 128u, "the 93C46 save length is not 128");
    read_save_payload(&twin, directory, payload, twin.len);
    require(payload[0] == 0x34u && payload[1] == 0x12u,
            "the guest's first EEPROM word was not saved");
    save_twin_close(&twin);
}

/* save_reload <content> <save-dir> read|noread: load and unload immediately.
   read compares the file before and after; noread is the wrong-content control
   that must not touch the first content's file. */
static void case_save_reload(const char *content_path, const char *directory,
                             const char *mode)
{
    const bool read_before = strcmp(mode, "read") == 0;
    size_t size = 0u;
    uint8_t *bytes;
    struct save_twin twin;
    uint8_t before[LYNX_SAVE_DATA_MAX];
    uint8_t after[LYNX_SAVE_DATA_MAX];
    struct retro_game_info game;

    require(read_before || strcmp(mode, "noread") == 0,
            "save_reload mode must be read or noread");
    save_twin_open(&twin, content_path);
    if (read_before) {
        read_save_payload(&twin, directory, before, twin.len);
    }

    bytes = read_file(content_path, &size);
    game = (struct retro_game_info){
        .path = content_path, .data = bytes, .size = size,
    };
    adapter_init();
    save_directory = directory;
    require(retro_load_game(&game), "adapter rejected the reload content");
    retro_unload_game();
    free(bytes);

    require(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == NULL,
            "RETRO_MEMORY_SAVE_RAM data is not null");
    require(retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0u,
            "RETRO_MEMORY_SAVE_RAM size is not zero");

    if (read_before) {
        read_save_payload(&twin, directory, after, twin.len);
        require(memcmp(before, after, twin.len) == 0,
                "the reload changed the save file");
    }
    save_twin_close(&twin);
}

/* save_corrupt <content> <save-dir>: a CRC-broken file is refused with exactly
   one log line and the unload flush publishes the zeroed device image. */
static void case_save_corrupt(const char *content_path, const char *directory)
{
    size_t size = 0u;
    uint8_t *bytes;
    struct save_twin twin;
    uint8_t payload[LYNX_SAVE_DATA_MAX];
    struct retro_game_info game;

    save_twin_open(&twin, content_path);
    require(twin.len == 128u, "the 93C46 save length is not 128");
    write_corrupt_save(&twin, directory);

    bytes = read_file(content_path, &size);
    game = (struct retro_game_info){
        .path = content_path, .data = bytes, .size = size,
    };
    adapter_init();
    save_directory = directory;
    save_log_lines = 0u;
    require(retro_load_game(&game), "adapter rejected the corrupt-load content");
    require(save_log_lines == 1u,
            "the corrupt save did not log exactly one line");
    require(strstr(last_save_log, "CRC mismatch") != NULL,
            "the corrupt save log line does not name the CRC");
    retro_unload_game();
    free(bytes);

    read_save_payload(&twin, directory, payload, twin.len);
    for (size_t i = 0u; i < twin.len; ++i) {
        require(payload[i] == 0u,
                "the corrupt load did not flush a zeroed image");
    }
    save_twin_close(&twin);
}

/* save_reset <content> <save-dir>: the pre-reset flush is visible immediately,
   and the unload after the reset leaves the file unchanged. */
static void case_save_reset(const char *content_path, const char *directory)
{
    size_t size = 0u;
    uint8_t *bytes = read_file(content_path, &size);
    struct save_twin twin;
    uint8_t before[LYNX_SAVE_DATA_MAX];
    uint8_t after[LYNX_SAVE_DATA_MAX];
    struct retro_game_info game = {
        .path = content_path, .data = bytes, .size = size,
    };

    adapter_init();
    save_directory = directory;
    require(retro_load_game(&game), "adapter rejected the reset content");
    for (unsigned i = 0; i < 30u; ++i) {
        retro_run();
    }
    retro_reset();
    free(bytes);

    save_twin_open(&twin, content_path);
    require(twin.len == 128u, "the 93C46 save length is not 128");
    read_save_payload(&twin, directory, before, twin.len);
    require(before[0] == 0x34u && before[1] == 0x12u,
            "the pre-reset flush did not save the guest word");
    retro_unload_game();
    read_save_payload(&twin, directory, after, twin.len);
    require(memcmp(before, after, twin.len) == 0,
            "the reset changed the save file");
    save_twin_close(&twin);
}

/* save_periodic <content> <save-dir>: the file is written by the 300-call
   flush, before any unload. */
static void case_save_periodic(const char *content_path, const char *directory)
{
    size_t size = 0u;
    uint8_t *bytes = read_file(content_path, &size);
    struct save_twin twin;
    uint8_t before[LYNX_SAVE_DATA_MAX];
    uint8_t after[LYNX_SAVE_DATA_MAX];
    struct retro_game_info game = {
        .path = content_path, .data = bytes, .size = size,
    };

    adapter_init();
    save_directory = directory;
    require(retro_load_game(&game), "adapter rejected the periodic content");
    for (unsigned i = 0; i < 305u; ++i) {
        retro_run();
    }
    free(bytes);

    save_twin_open(&twin, content_path);
    require(twin.len == 128u, "the 93C46 save length is not 128");
    read_save_payload(&twin, directory, before, twin.len);
    require(before[0] == 0x34u && before[1] == 0x12u,
            "the periodic flush did not write by 305 frames");
    retro_unload_game();
    read_save_payload(&twin, directory, after, twin.len);
    require(memcmp(before, after, twin.len) == 0,
            "the unload changed the periodically flushed file");
    save_twin_close(&twin);
}

/* save_unserialize <content> <save-dir>: a restored snapshot whose EEPROM
   bytes are a distinct pattern is published by the unserialize flush. */
static void case_save_unserialize(const char *content_path, const char *directory)
{
    size_t size = 0u;
    uint8_t *bytes = read_file(content_path, &size);
    struct save_twin twin;
    uint8_t first[LYNX_SAVE_DATA_MAX];
    uint8_t after[LYNX_SAVE_DATA_MAX];
    uint8_t pattern[LYNX_SAVE_DATA_MAX];
    struct retro_game_info game = {
        .path = content_path, .data = bytes, .size = size,
    };
    size_t snapshot_size;
    size_t written = 0u;
    uint8_t *snapshot;

    adapter_init();
    save_directory = directory;
    require(retro_load_game(&game), "adapter rejected the unserialize content");
    for (unsigned i = 0; i < 305u; ++i) {
        retro_run();
    }
    free(bytes);

    save_twin_open(&twin, content_path);
    require(twin.len == 128u, "the 93C46 save length is not 128");
    read_save_payload(&twin, directory, first, twin.len);
    for (size_t i = 0u; i < twin.len; ++i) {
        pattern[i] = (uint8_t)(0x5Au ^ (uint8_t)i);
    }
    require(lynx_eeprom_load(twin.machine, twin.key, pattern, twin.len) == LYNX_OK,
            "apply the distinct EEPROM pattern to the twin");

    snapshot_size = retro_serialize_size();
    require(snapshot_size > 0u,
            "the unserialize content reports no snapshot size");
    snapshot = malloc(snapshot_size);
    require(snapshot != NULL, "allocate the twin snapshot");
    require(lynx_snapshot_save(twin.machine, snapshot, snapshot_size, &written) ==
                    LYNX_OK &&
                written == snapshot_size,
            "save the twin snapshot");
    require(retro_unserialize(snapshot, snapshot_size),
            "the adapter refused the twin snapshot");

    read_save_payload(&twin, directory, after, twin.len);
    require(memcmp(after, pattern, twin.len) == 0,
            "the unserialize flush did not publish the restored EEPROM");
    require(memcmp(first, after, twin.len) != 0,
            "the restored EEPROM did not differ from the periodic flush");
    free(snapshot);
    retro_unload_game();
    save_twin_close(&twin);
}

/* HOST-04: the committed .info is the frontend's contract. Every advertised
   field is compared with the binary's own reported values, the captured
   environment calls and a live synthetic cartridge load. A mismatch names its
   field so the per-field mutation controls can prove they failed for their own
   reason. */
static void case_info_contract(const char *path)
{
    struct info_file info;
    memset(&info, 0, sizeof info);
    require(parse_info_file(path, &info), "cannot parse the committed .info");

    /* Two calls must return byte-identical structs. Both buffers start equal so
       any padding the callee leaves untouched cannot differ. */
    struct retro_system_info first;
    struct retro_system_info second;
    memset(&first, 0, sizeof first);
    memset(&second, 0, sizeof second);
    retro_get_system_info(&first);
    retro_get_system_info(&second);
    require(memcmp(&first, &second, sizeof first) == 0,
            "info_contract: retro_get_system_info is not stable");

    const char *corename = info_require(&info, "corename");
    require(strcmp(corename, first.library_name) == 0,
            "info_contract: corename does not match the binary library_name");

    const char *extensions = info_require(&info, "supported_extensions");
    require(strcmp(extensions, first.valid_extensions) == 0,
            "info_contract: supported_extensions does not match the binary valid_extensions");
    require(strcmp(extensions, "bll|lnx") == 0,
            "info_contract: supported_extensions is not exactly bll|lnx");

    const char *systemname = info_require(&info, "systemname");
    require(*systemname != '\0', "info_contract: systemname is empty");
    const char *database = info_require(&info, "database");
    require(*database != '\0', "info_contract: database is empty");

    const char *firmware_count = info_require(&info, "firmware_count");
    require(strcmp(firmware_count, "0") == 0,
            "info_contract: firmware_count is not 0");
    require(first.need_fullpath == false,
            "info_contract: firmware_count is 0 but the binary needs a full path");

    const char *core_options = info_lookup(&info, "core_options");
    if (core_options != NULL) {
        require(strcmp(core_options, "false") == 0,
                "info_contract: core_options is present and not false");
    }

    /* The adapter owns its save format: an identity-and-config-keyed .lsv file,
       never the libretro save-RAM interface. RetroArch reads libretro_saves to
       decide whether to expect a .srm, so a missing or true value is a contract
       break, and the notes value must tell the player where the save goes. */
    const char *libretro_saves = info_require(&info, "libretro_saves");
    require(strcmp(libretro_saves, "false") == 0,
            "info_contract: libretro_saves is not false");
    const char *notes = info_require(&info, "notes");
    require(strstr(notes, ".lsv") != NULL,
            "info_contract: notes does not name .lsv");

    /* The savestate field and the descriptor and core-option runtime claims
       are observed through a real load of the synthetic direct .lnx. */
    uint8_t *image = make_direct_lnx();
    require(image != NULL, "info_contract: allocate the synthetic .lnx");
    adapter_init();
    core_option_calls = 0u;
    reported_descriptors = NULL;
    descriptor_calls = 0u;
    struct retro_game_info game = {
        .path = "info-contract.lnx", .data = image, .size = DIRECT_LNX_LEN,
    };
    require(retro_load_game(&game), "info_contract: adapter rejected the synthetic .lnx");

    const char *savestate = info_require(&info, "savestate");
    if (retro_serialize_size() > 0u) {
        require(strcmp(savestate, "true") == 0,
                "info_contract: savestate is not true while the binary serializes");
    } else {
        require(strcmp(savestate, "false") == 0,
                "info_contract: savestate is not false while the binary does not serialize");
    }

    require(descriptor_calls >= 1u && reported_descriptors != NULL,
            "info_contract: no SET_INPUT_DESCRIPTORS call was captured");
    size_t rows = 0u;
    while (reported_descriptors[rows].description != NULL) {
        ++rows;
    }
    require(rows == 9u,
            "info_contract: SET_INPUT_DESCRIPTORS does not carry nine rows");

    require(core_option_calls == 0u,
            "info_contract: core_options is absent but the binary published options or variables");

    free(image);
    retro_unload_game();
}

static void case_load_bll(void)
{
    lynx_identity id;
    adapter_init();
    require(!lynxplosion_libretro_identity(&id), "identity before any load");
    struct retro_game_info game = {
        .path = "minimal.bll", .data = minimal_bll, .size = sizeof minimal_bll,
    };
    require(retro_load_game(&game), "adapter rejected the minimal BLL");
    require(lynxplosion_libretro_identity(&id), "identity after the BLL load");
    require(id.content_format == LYNX_CONTENT_BS93, "BLL content format");
    require(id.startup_tier == LYNX_STARTUP_A, "BLL startup tier");
    require(id.entry_addr == 0x0200u, "BLL entry address");
    retro_unload_game();
}

static void case_load_lnx(void)
{
    uint8_t *image = make_direct_lnx();
    require(image != NULL, "allocate the direct .lnx fixture");
    adapter_init();
    struct retro_game_info game = {
        .path = "direct.lnx", .data = image, .size = DIRECT_LNX_LEN,
    };
    require(retro_load_game(&game), "adapter rejected the direct .lnx");
    lynx_identity id;
    require(lynxplosion_libretro_identity(&id), "identity after the direct .lnx load");
    require(id.content_format == LYNX_CONTENT_LNX, "direct .lnx content format");
    require(id.startup_tier == LYNX_STARTUP_CART, "direct .lnx startup tier");
    free(image);
    retro_unload_game();

    uint8_t *shim = make_shim_lnx();
    require(shim != NULL, "allocate the shim .lnx fixture");
    struct retro_game_info shim_game = {
        .path = "shim.lnx", .data = shim, .size = SHIM_LNX_LEN,
    };
    require(retro_load_game(&shim_game), "adapter rejected the shim .lnx");
    require(lynxplosion_libretro_identity(&id), "identity after the shim .lnx load");
    require(id.content_format == LYNX_CONTENT_LNX, "shim .lnx content format");
    require(id.startup_tier == LYNX_STARTUP_SHIM, "shim .lnx startup tier");
    require(id.entry_addr == 0xFE00u, "shim .lnx entry address");
    free(shim);
    retro_unload_game();
}

static void case_identity(void)
{
    adapter_init();
    lynx_identity id;
    require(!lynxplosion_libretro_identity(&id), "identity before any load");

    uint8_t *image = make_direct_lnx();
    require(image != NULL, "allocate the direct .lnx fixture");
    struct retro_game_info game = {
        .path = "identity.lnx", .data = image, .size = DIRECT_LNX_LEN,
    };
    require(retro_load_game(&game), "adapter rejected the identity .lnx");
    require(lynxplosion_libretro_identity(&id), "identity after the identity .lnx load");
    require(id.content_format == LYNX_CONTENT_LNX, "identity .lnx content format");
    require(id.startup_tier == LYNX_STARTUP_CART, "identity .lnx startup tier");

    bool content_nonzero = false;
    bool payload_nonzero = false;
    for (size_t i = 0; i < 32u; ++i) {
        content_nonzero |= id.content_sha256[i] != 0u;
        payload_nonzero |= id.payload_sha256[i] != 0u;
    }
    require(content_nonzero, "identity .lnx content digest is zero");
    require(payload_nonzero, "identity .lnx payload digest is zero");

    require(strstr(last_log, "format=lnx") != NULL, "log line format");
    require(strstr(last_log, "extension=lnx") != NULL, "log line extension");
    require(strstr(last_log, "startup=cart") != NULL, "log line startup");
    require(has_hex64(last_log, "content_sha256="), "log line content digest");
    require(has_hex64(last_log, "payload_sha256="), "log line payload digest");

    uint8_t first_content[32];
    uint8_t first_payload[32];
    memcpy(first_content, id.content_sha256, 32u);
    memcpy(first_payload, id.payload_sha256, 32u);

    /* The same bytes load twice with identical digests. */
    require(retro_load_game(&game), "adapter rejected the same .lnx twice");
    require(lynxplosion_libretro_identity(&id), "identity after the second load");
    require(memcmp(id.content_sha256, first_content, 32u) == 0,
            "content digest is not stable");
    require(memcmp(id.payload_sha256, first_payload, 32u) == 0,
            "payload digest is not stable");

    /* One changed data byte changes both digests. */
    image[64u] = (uint8_t)(image[64u] ^ 0xFFu);
    require(retro_load_game(&game), "adapter rejected the changed .lnx");
    require(lynxplosion_libretro_identity(&id), "identity after the changed load");
    require(memcmp(id.content_sha256, first_content, 32u) != 0,
            "content digest ignored a byte change");
    require(memcmp(id.payload_sha256, first_payload, 32u) != 0,
            "payload digest ignored a byte change");
    free(image);
    retro_unload_game();

    /* The BLL case sets its own path so the extension hint is bll. */
    struct retro_game_info bll_game = {
        .path = "identity.bll", .data = minimal_bll, .size = sizeof minimal_bll,
    };
    require(retro_load_game(&bll_game), "adapter rejected the identity BLL");
    require(strstr(last_log, "format=bll") != NULL, "BLL log line format");
    require(strstr(last_log, "extension=bll") != NULL, "BLL log line extension");
    require(strstr(last_log, "startup=a") != NULL, "BLL log line startup");
    retro_unload_game();
}

static void case_reset(void)
{
    uint8_t *shim = make_shim_lnx();
    require(shim != NULL, "allocate the shim .lnx fixture");
    adapter_init();
    struct retro_game_info game = {
        .path = "reset.lnx", .data = shim, .size = SHIM_LNX_LEN,
    };
    require(retro_load_game(&game), "adapter rejected the shim .lnx");
    lynx_identity before;
    require(lynxplosion_libretro_identity(&before), "identity before the reset");
    free(shim);

    retro_reset();

    lynx_identity after;
    require(lynxplosion_libretro_identity(&after), "identity after the reset");
    require(after.content_format == before.content_format, "reset changed the content format");
    require(after.startup_tier == before.startup_tier, "reset changed the startup tier");
    require(after.entry_addr == before.entry_addr, "reset changed the entry address");
    require(memcmp(after.content_sha256, before.content_sha256, 32u) == 0,
            "reset changed the content digest");
    require(memcmp(after.payload_sha256, before.payload_sha256, 32u) == 0,
            "reset changed the payload digest");

    const unsigned frames_before = video_calls;
    for (unsigned i = 0; i < 30; ++i) {
        retro_run();
    }
    require(video_calls > frames_before, "the presented frame counter did not advance");
    require(!guest_stopped_logged, "the .lnx guest stopped after the reset");
    retro_unload_game();
}

static void case_load_large(void)
{
    adapter_init();

    /* The maximum accepted .lnx: 64 + 524288 bytes. */
    uint8_t *max = make_large_lnx(64u + LARGE_LNX_CAPACITY);
    require(max != NULL, "allocate the maximum .lnx");
    struct retro_game_info game = {
        .path = "large.lnx", .data = max, .size = 64u + LARGE_LNX_CAPACITY,
    };
    require(retro_load_game(&game), "adapter rejected the maximum .lnx");
    lynx_identity id;
    require(lynxplosion_libretro_identity(&id), "identity after the maximum .lnx");
    require(id.object_len == 64u + LARGE_LNX_CAPACITY, "maximum .lnx object length");
    require(id.content_len == LARGE_LNX_CAPACITY, "maximum .lnx content length");
    require(id.content_format == LYNX_CONTENT_LNX, "maximum .lnx content format");
    free(max);
    retro_unload_game();

    /* One byte over the maximum: the adapter refuses it and the direct loader
       reports LYNX_ERR_RANGE. */
    const size_t over_len = 64u + LARGE_LNX_CAPACITY + 1u;
    uint8_t *over = make_large_lnx(over_len);
    require(over != NULL, "allocate the over-large .lnx");
    struct retro_game_info over_game = {
        .path = "over.lnx", .data = over, .size = over_len,
    };
    require(!retro_load_game(&over_game), "adapter accepted the over-large .lnx");
    lynx_machine *m = open_machine();
    require(lynx_load_lnx(m, over, over_len) == LYNX_ERR_RANGE,
            "direct loader did not refuse the over-large .lnx");
    close_machine(m);
    free(over);

    /* The largest representable BLL: a 65535-byte object at 0x0200 whose
       65525-byte payload overflows the 64 KiB address space. */
    uint8_t *big_bll = make_bll_object(65535u, 0xFFFFu, 0x0200u);
    require(big_bll != NULL, "allocate the 65535-byte BLL");
    struct retro_game_info big_game = {
        .path = "big.bll", .data = big_bll, .size = 65535u,
    };
    require(!retro_load_game(&big_game), "adapter accepted the 65535-byte BLL");
    m = open_machine();
    require(lynx_load_bll(m, big_bll, 65535u) == LYNX_ERR_RANGE,
            "direct loader did not refuse the 65535-byte BLL");
    close_machine(m);
    free(big_bll);

    /* A 12-byte object declaring 11 is a declared-length mismatch, not a
       range refusal. */
    uint8_t *short_bll = make_bll_object(12u, 11u, 0x0200u);
    require(short_bll != NULL, "allocate the declared-length BLL");
    struct retro_game_info short_game = {
        .path = "short.bll", .data = short_bll, .size = 12u,
    };
    require(!retro_load_game(&short_game), "adapter accepted the declared-length mismatch");
    m = open_machine();
    require(lynx_load_bll(m, short_bll, 12u) == LYNX_ERR_SIZE,
            "direct loader did not report LYNX_ERR_SIZE");
    close_machine(m);
    free(short_bll);

    /* A 65536-byte object is refused at the UINT16_MAX bound before the
       declared-length check. */
    uint8_t *huge_bll = make_bll_object(65536u, 0xFFFFu, 0x0200u);
    require(huge_bll != NULL, "allocate the 65536-byte BLL");
    struct retro_game_info huge_game = {
        .path = "huge.bll", .data = huge_bll, .size = 65536u,
    };
    require(!retro_load_game(&huge_game), "adapter accepted the 65536-byte BLL");
    m = open_machine();
    require(lynx_load_bll(m, huge_bll, 65536u) == LYNX_ERR_RANGE,
            "direct loader did not refuse the 65536-byte BLL");
    close_machine(m);
    free(huge_bll);
}

static void case_serialize_unloaded(void)
{
    adapter_init();
    uint8_t buffer[1] = {0};
    require(retro_serialize_size() == 0, "unloaded serialize size is not zero");
    require(!retro_serialize(buffer, sizeof buffer), "unloaded serialize succeeded");
    require(!retro_unserialize(buffer, sizeof buffer), "unloaded unserialize succeeded");
}

static void case_serialize(void)
{
    uint8_t *image = make_direct_lnx();
    require(image != NULL, "allocate the serialize .lnx fixture");
    adapter_init();
    struct retro_game_info game = {
        .path = "serialize.lnx", .data = image, .size = DIRECT_LNX_LEN,
    };
    require(retro_load_game(&game), "adapter rejected the serialize .lnx");
    require(retro_serialize_size() == CART_SNAPSHOT_SIZE, "cartridge snapshot size");
    require(retro_serialize_size() == CART_SNAPSHOT_SIZE,
            "cartridge snapshot size is not constant");

    uint8_t *first = malloc(CART_SNAPSHOT_SIZE);
    uint8_t *second = malloc(CART_SNAPSHOT_SIZE);
    uint8_t *short_buffer = malloc(CART_SNAPSHOT_SIZE);
    require(first != NULL && second != NULL && short_buffer != NULL,
            "allocate snapshot buffers");
    require(retro_serialize(first, CART_SNAPSHOT_SIZE), "save the first snapshot");

    for (unsigned i = 0; i < 8; ++i) {
        retro_run();
    }
    require(retro_unserialize(first, CART_SNAPSHOT_SIZE), "restore the saved snapshot");
    require(retro_serialize(second, CART_SNAPSHOT_SIZE), "save after the restore");
    require(memcmp(first, second, CART_SNAPSHOT_SIZE) == 0,
            "save/restore round trip is not byte-identical");

    memset(short_buffer, 0xAA, CART_SNAPSHOT_SIZE);
    require(!retro_serialize(short_buffer, CART_SNAPSHOT_SIZE - 1u),
            "a short save buffer was accepted");
    bool untouched = true;
    for (size_t i = 0; i < CART_SNAPSHOT_SIZE; ++i) {
        untouched &= short_buffer[i] == 0xAAu;
    }
    require(untouched, "a refused short save wrote to the buffer");
    require(!retro_unserialize(first, CART_SNAPSHOT_SIZE - 1u),
            "a short restore buffer was accepted");
    require(!retro_unserialize(first, 0), "a zero-length restore was accepted");
    require(retro_serialize(second, CART_SNAPSHOT_SIZE),
            "a fresh save failed after the refusals");
    require(memcmp(first, second, CART_SNAPSHOT_SIZE) == 0,
            "a refused restore changed the machine");

    free(short_buffer);
    free(second);
    free(first);
    free(image);
    retro_unload_game();

    /* INT-02: a restore must clear the adapter's guest-stop latch. This BLL
       executes LDA #$AA and then 0x07, an opcode the profile-NONE table leaves
       undefined, so the first retro_run drives the guest to a stop. Restoring
       the pre-stop snapshot and running again must advance the machine; a
       latch left set would skip run_guest and leave the snapshot unchanged. */
    static const uint8_t stop_program[] = {0xA9u, 0xAAu, 0x07u};
    const size_t stop_len = 10u + sizeof stop_program;
    uint8_t *stop_bll = make_bll_object(stop_len, (uint16_t)stop_len, 0x0200u);
    require(stop_bll != NULL, "allocate the stop BLL fixture");
    memcpy(stop_bll + 10u, stop_program, sizeof stop_program);
    struct retro_game_info stop_game = {
        .path = "stop.bll", .data = stop_bll, .size = stop_len,
    };
    require(retro_load_game(&stop_game), "adapter rejected the stop BLL fixture");
    const size_t stop_size = retro_serialize_size();
    require(stop_size > 0u, "the stop BLL fixture reports no snapshot size");
    uint8_t *before = malloc(stop_size);
    uint8_t *after = malloc(stop_size);
    require(before != NULL && after != NULL, "allocate stop-resume snapshot buffers");
    require(retro_serialize(before, stop_size), "save the pre-stop snapshot");

    guest_stopped_logged = false;
    retro_run();
    require(guest_stopped_logged, "the stop BLL fixture did not drive the guest to a stop");

    require(retro_unserialize(before, stop_size), "restore the pre-stop snapshot");
    retro_run();
    require(retro_serialize(after, stop_size), "save after the restored run");
    require(memcmp(before, after, stop_size) != 0,
            "a restored machine did not advance after a guest stop");

    free(after);
    free(before);
    free(stop_bll);
    retro_unload_game();
}

static void case_serialize_cross_build(void)
{
    uint8_t *image = make_direct_lnx();
    require(image != NULL, "allocate the cross-build .lnx fixture");
    adapter_init();
    struct retro_game_info game = {
        .path = "cross.lnx", .data = image, .size = DIRECT_LNX_LEN,
    };
    require(retro_load_game(&game), "adapter rejected the cross-build .lnx");

    uint8_t *valid = malloc(CART_SNAPSHOT_SIZE);
    uint8_t *tampered = malloc(CART_SNAPSHOT_SIZE);
    uint8_t *fresh = malloc(CART_SNAPSHOT_SIZE);
    require(valid != NULL && tampered != NULL && fresh != NULL,
            "allocate cross-build snapshot buffers");
    require(retro_serialize(valid, CART_SNAPSHOT_SIZE), "save the valid snapshot");
    memcpy(tampered, valid, CART_SNAPSHOT_SIZE);
    tampered[16] ^= 0xFFu; /* First build-id byte in the format-11 header. */
    require(!retro_unserialize(tampered, CART_SNAPSHOT_SIZE),
            "a cross-build restore was accepted");
    require(retro_serialize(fresh, CART_SNAPSHOT_SIZE),
            "a fresh save failed after the cross-build refusal");
    require(memcmp(valid, fresh, CART_SNAPSHOT_SIZE) == 0,
            "a refused cross-build restore changed the machine");

    free(fresh);
    free(tampered);
    free(valid);
    free(image);
    retro_unload_game();
}

static void case_input_descriptors(void)
{
    static const unsigned expected_ids[] = {
        RETRO_DEVICE_ID_JOYPAD_UP,
        RETRO_DEVICE_ID_JOYPAD_DOWN,
        RETRO_DEVICE_ID_JOYPAD_LEFT,
        RETRO_DEVICE_ID_JOYPAD_RIGHT,
        RETRO_DEVICE_ID_JOYPAD_A,
        RETRO_DEVICE_ID_JOYPAD_B,
        RETRO_DEVICE_ID_JOYPAD_L,
        RETRO_DEVICE_ID_JOYPAD_R,
        RETRO_DEVICE_ID_JOYPAD_START,
    };
    static const char *expected_descriptions[] = {
        "D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right",
        "A", "B", "Option 1", "Option 2", "Pause",
    };
    const size_t rows = sizeof expected_ids / sizeof expected_ids[0];

    uint8_t *image = make_direct_lnx();
    require(image != NULL, "allocate the descriptor .lnx fixture");
    adapter_init();
    reported_descriptors = NULL;
    descriptor_calls = 0;
    struct retro_game_info game = {
        .path = "descriptors.lnx", .data = image, .size = DIRECT_LNX_LEN,
    };
    require(retro_load_game(&game), "adapter rejected the descriptor .lnx");
    require(reported_descriptors != NULL, "the adapter reported no input descriptors");
    require(descriptor_calls == 1, "the adapter did not report descriptors once");
    const struct retro_input_descriptor *first = reported_descriptors;
    for (size_t i = 0; i < rows; ++i) {
        require(first[i].port == 0, "descriptor port");
        require(first[i].device == RETRO_DEVICE_JOYPAD, "descriptor device");
        require(first[i].index == 0, "descriptor index");
        require(first[i].id == expected_ids[i], "descriptor id order");
        require(first[i].description != NULL &&
                strcmp(first[i].description, expected_descriptions[i]) == 0,
                "descriptor description");
    }
    require(first[rows].port == 0 && first[rows].device == 0 &&
            first[rows].index == 0 && first[rows].id == 0 &&
            first[rows].description == NULL,
            "the descriptor table is not NULL-terminated");

    /* A second load reports the same order and ids. */
    struct retro_input_descriptor copy[10];
    memcpy(copy, first, sizeof copy);
    reported_descriptors = NULL;
    require(retro_load_game(&game), "adapter rejected the descriptor .lnx twice");
    require(reported_descriptors != NULL, "the second load reported no descriptors");
    require(descriptor_calls == 2, "the adapter did not report descriptors twice");
    const struct retro_input_descriptor *second = reported_descriptors;
    for (size_t i = 0; i <= rows; ++i) {
        require(second[i].port == copy[i].port, "descriptor port is not stable");
        require(second[i].device == copy[i].device, "descriptor device is not stable");
        require(second[i].index == copy[i].index, "descriptor index is not stable");
        require(second[i].id == copy[i].id, "descriptor id is not stable");
        if (copy[i].description == NULL) {
            require(second[i].description == NULL, "descriptor terminator changed");
        } else {
            require(second[i].description != NULL &&
                    strcmp(second[i].description, copy[i].description) == 0,
                    "descriptor description is not stable");
        }
    }

    free(image);
    retro_unload_game();
}

static void case_input_empty(void)
{
    uint8_t *image = make_input_lnx();
    require(image != NULL, "allocate the input-responsive .lnx fixture");
    struct retro_game_info game = {
        .path = "input.lnx", .data = image, .size = INPUT_LNX_LEN,
    };

    adapter_init();

    /* Released: no input-state callback at all. The guest stores the pad byte
       it read to RAM $0400, so the snapshot carries the guest's own read. */
    retro_set_input_state(NULL);
    retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    require(retro_load_game(&game), "adapter rejected the input-responsive .lnx");
    require(retro_serialize_size() == CART_SNAPSHOT_SIZE, "input snapshot size");
    uint8_t *released = malloc(CART_SNAPSHOT_SIZE);
    require(released != NULL, "allocate the released snapshot");
    for (unsigned i = 0; i < 30; ++i) {
        retro_run();
    }
    require(retro_serialize(released, CART_SNAPSHOT_SIZE), "save the released snapshot");
    require(released[SNAPSHOT_PAD_OFFSET] == 0x00u,
            "the released guest read a nonzero pad");

    /* JOYPAD plus a pressed callback: the guest sees A and the snapshot changes. */
    press_a = true;
    retro_set_input_state(input_state_pressed);
    retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    require(retro_load_game(&game), "adapter rejected the pressed .lnx");
    uint8_t *pressed = malloc(CART_SNAPSHOT_SIZE);
    require(pressed != NULL, "allocate the pressed snapshot");
    for (unsigned i = 0; i < 30; ++i) {
        retro_run();
    }
    require(retro_serialize(pressed, CART_SNAPSHOT_SIZE), "save the pressed snapshot");
    require(memcmp(released, pressed, CART_SNAPSHOT_SIZE) != 0,
            "the A press did not change the serialized guest state under JOYPAD");
    require(pressed[SNAPSHOT_PAD_OFFSET] != released[SNAPSHOT_PAD_OFFSET],
            "the guest did not read the pressed pad byte");
    require((pressed[SNAPSHOT_PAD_OFFSET] & 0x01u) != 0u,
            "the A bit did not reach the guest's $FCB0 read");

    /* RETRO_DEVICE_NONE with the same pressed callback: the button is dropped
       before it reaches the guest, so the snapshot matches the released one. */
    retro_set_controller_port_device(0, RETRO_DEVICE_NONE);
    require(retro_load_game(&game), "adapter rejected the disabled .lnx");
    uint8_t *disabled = malloc(CART_SNAPSHOT_SIZE);
    require(disabled != NULL, "allocate the disabled snapshot");
    for (unsigned i = 0; i < 30; ++i) {
        retro_run();
    }
    require(retro_serialize(disabled, CART_SNAPSHOT_SIZE), "save the disabled snapshot");
    require(memcmp(released, disabled, CART_SNAPSHOT_SIZE) == 0,
            "the A press reached the guest under RETRO_DEVICE_NONE");
    require(disabled[SNAPSHOT_PAD_OFFSET] == released[SNAPSHOT_PAD_OFFSET],
            "the disabled guest read a nonzero pad");

    press_a = false;
    retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    free(disabled);
    free(pressed);
    free(released);
    free(image);
    retro_unload_game();
}

/* Runs frames until two consecutive presented hashes are equal, returning the
   stable released hash. Bounded so a fixture that never settles fails loudly. */
static uint32_t run_until_stable(void)
{
    uint32_t previous = 0;
    bool have_previous = false;
    for (unsigned i = 0; i < TIMING_STABLE_LIMIT; ++i) {
        retro_run();
        if (have_previous && last_video_hash == previous) {
            return last_video_hash;
        }
        previous = last_video_hash;
        have_previous = true;
    }
    require(false, "the fixture did not reach a stable presented frame");
    return 0;
}

static void case_input_timing(const char *path)
{
    size_t size = 0;
    uint8_t *bytes = read_file(path, &size);
    adapter_init();
    retro_set_input_state(input_state_pressed);
    retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    press_a = false;
    struct retro_game_info game = {.path = path, .data = bytes, .size = size};
    require(retro_load_game(&game), "adapter rejected the pinned av_probe fixture");
    free(bytes);

    const uint32_t stable = run_until_stable();

    /* No frame before the press may change. */
    for (unsigned i = 0; i < TIMING_PRE_FRAMES; ++i) {
        retro_run();
        require(last_video_hash == stable, "a frame before the press changed");
    }

    /* Set A before call K (the first call in this window) and find the first
       presented frame that reflects it. The poll-at-top order applies the pad
       before the same call's advance, so the offset is the fixture's measured
       intrinsic latency, never an assumed N+1. */
    press_a = true;
    unsigned first_changed = TIMING_WINDOW;
    for (unsigned i = 0; i < TIMING_WINDOW; ++i) {
        retro_run();
        if (last_video_hash != stable) {
            first_changed = i;
            break;
        }
    }
    require(first_changed == AV_PROBE_PRESS_LATENCY_FRAMES,
            "the press was not observed at K + AV_PROBE_PRESS_LATENCY_FRAMES");

    /* Release A and find the first frame that returns to the stable hash. */
    press_a = false;
    unsigned first_returned = TIMING_WINDOW;
    for (unsigned i = 0; i < TIMING_WINDOW; ++i) {
        retro_run();
        if (last_video_hash == stable) {
            first_returned = i;
            break;
        }
    }
    require(first_returned == AV_PROBE_PRESS_LATENCY_FRAMES,
            "the release was not observed at R + AV_PROBE_PRESS_LATENCY_FRAMES");

    retro_unload_game();
}

int main(int argc, char **argv)
{
    require(argc >= 2, "expected a test case name");
    if (strcmp(argv[1], "input_timing") == 0) {
        require(argc == 3, "input_timing expects a fixture path");
        case_input_timing(argv[2]);
        puts("libretro test: ok");
        return EXIT_SUCCESS;
    }
    if (strcmp(argv[1], "info_contract") == 0) {
        require(argc == 3, "info_contract expects a .info path");
        case_info_contract(argv[2]);
        puts("libretro test: ok");
        return EXIT_SUCCESS;
    }
    if (strcmp(argv[1], "save_write") == 0) {
        require(argc == 4, "save_write expects a content path and a save directory");
        case_save_write(argv[2], argv[3]);
        puts("libretro test: ok");
        return EXIT_SUCCESS;
    }
    if (strcmp(argv[1], "save_reload") == 0) {
        require(argc == 5,
                "save_reload expects a content path, a save directory and read|noread");
        case_save_reload(argv[2], argv[3], argv[4]);
        puts("libretro test: ok");
        return EXIT_SUCCESS;
    }
    if (strcmp(argv[1], "save_corrupt") == 0) {
        require(argc == 4, "save_corrupt expects a content path and a save directory");
        case_save_corrupt(argv[2], argv[3]);
        puts("libretro test: ok");
        return EXIT_SUCCESS;
    }
    if (strcmp(argv[1], "save_reset") == 0) {
        require(argc == 4, "save_reset expects a content path and a save directory");
        case_save_reset(argv[2], argv[3]);
        puts("libretro test: ok");
        return EXIT_SUCCESS;
    }
    if (strcmp(argv[1], "save_periodic") == 0) {
        require(argc == 4, "save_periodic expects a content path and a save directory");
        case_save_periodic(argv[2], argv[3]);
        puts("libretro test: ok");
        return EXIT_SUCCESS;
    }
    if (strcmp(argv[1], "save_unserialize") == 0) {
        require(argc == 4, "save_unserialize expects a content path and a save directory");
        case_save_unserialize(argv[2], argv[3]);
        puts("libretro test: ok");
        return EXIT_SUCCESS;
    }
    require(argc == 2, "expected a test case name");
    if (strcmp(argv[1], "load_bll") == 0) {
        case_load_bll();
    } else if (strcmp(argv[1], "load_lnx") == 0) {
        case_load_lnx();
    } else if (strcmp(argv[1], "reset") == 0) {
        case_reset();
    } else if (strcmp(argv[1], "identity") == 0) {
        case_identity();
    } else if (strcmp(argv[1], "load_large") == 0) {
        case_load_large();
    } else if (strcmp(argv[1], "serialize_unloaded") == 0) {
        case_serialize_unloaded();
    } else if (strcmp(argv[1], "serialize") == 0) {
        case_serialize();
    } else if (strcmp(argv[1], "serialize_cross_build") == 0) {
        case_serialize_cross_build();
    } else if (strcmp(argv[1], "input_descriptors") == 0) {
        case_input_descriptors();
    } else if (strcmp(argv[1], "input_empty") == 0) {
        case_input_empty();
    } else {
        require(false, "unknown test case");
    }
    puts("libretro test: ok");
    return EXIT_SUCCESS;
}
