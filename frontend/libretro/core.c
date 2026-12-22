/* SPDX-License-Identifier: Apache-2.0 */
#include "libretro.h"
#include "lynxplosion.h"
#include "lynxplosion_libretro_identity.h"
#include "save_file.h"

#include <stdlib.h>
#include <string.h>

enum {
    MASTER_HZ = 16000000,
    FRONTEND_FPS = 60,
    PCM_CAPACITY = LYNX_AUDIO_RATE_NUM / FRONTEND_FPS + 2,
    EVENT_CAPACITY = 256,
    MAX_ADVANCES = 1024
};

static retro_environment_t environment;
static retro_video_refresh_t video_refresh;
static retro_input_poll_t input_poll;
static retro_input_state_t input_state;
static retro_audio_sample_t audio_sample;
static retro_audio_sample_batch_t audio_batch;
static retro_log_printf_t log_message;
static bool joypad_enabled = true;

static lynx_machine *machine;
static uint8_t *content;
static size_t content_size;
static unsigned clock_remainder;
static bool guest_stopped;

/* Host-owned save persistence. The core owns the EEPROM bytes and the key; the
   adapter resolves the frontend save directory and schedules the flushes. */
static lynx_save save_state;
static uint8_t save_key[32];
static size_t save_len;
static unsigned save_run_count;
static bool save_active;

static uint32_t pixels[LYNX_FRAME_MAX_ROWS][LYNX_FRAME_WIDTH];
static uint8_t pens[LYNX_FRAME_PENS_CAPACITY], palettes[LYNX_FRAME_PALETTE_CAPACITY];
static uint64_t line_ticks[LYNX_FRAME_LINE_TICKS_CAPACITY];
static lynx_pcm_frame pcm[PCM_CAPACITY];
static lynx_audio_event events[EVENT_CAPACITY];
static const lynx_av_buffers av = {
    .struct_size = sizeof(lynx_av_buffers),
    .frame = {
        .struct_size = sizeof(lynx_frame_buffers),
        .pens = pens, .pens_capacity = LYNX_FRAME_PENS_CAPACITY,
        .palettes = palettes, .palettes_capacity = LYNX_FRAME_PALETTE_CAPACITY,
        .line_ticks = line_ticks, .line_ticks_capacity = LYNX_FRAME_LINE_TICKS_CAPACITY,
    },
    .pcm = pcm, .pcm_capacity = PCM_CAPACITY,
    .events = events, .event_capacity = EVENT_CAPACITY,
};

void retro_set_environment(retro_environment_t cb) { environment = cb; }
void retro_set_video_refresh(retro_video_refresh_t cb) { video_refresh = cb; }
void retro_set_input_poll(retro_input_poll_t cb) { input_poll = cb; }
void retro_set_input_state(retro_input_state_t cb) { input_state = cb; }
void retro_set_audio_sample(retro_audio_sample_t cb) { audio_sample = cb; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch = cb; }

unsigned retro_api_version(void) { return RETRO_API_VERSION; }

void retro_get_system_info(struct retro_system_info *info)
{
    *info = (struct retro_system_info){
        .library_name = "Lynxplosion",
        .library_version = "0.1.0-preview",
        .valid_extensions = "bll|lnx",
    };
}

void retro_get_system_av_info(struct retro_system_av_info *info)
{
    *info = (struct retro_system_av_info){
        .geometry = {LYNX_FRAME_WIDTH, LYNX_FRAME_MAX_ROWS,
                     LYNX_FRAME_WIDTH, LYNX_FRAME_MAX_ROWS, 0.0f},
        .timing = {FRONTEND_FPS, LYNX_AUDIO_RATE_NUM},
    };
}

void retro_init(void)
{
    struct retro_log_callback log = {0};
    log_message = (environment && environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log))
        ? log.log : NULL;
    joypad_enabled = true;
}

static void clear_presentation(void)
{
    clock_remainder = 0;
    guest_stopped = false;
    memset(pixels, 0, sizeof pixels);
}

/* The save module's static reason strings are forwarded as one warning line.
   The prefix lets the adapter's own tests count save refusals without parsing
   the module. */
static void save_log(void *ctx, const char *message)
{
    (void)ctx;
    if (log_message != NULL) {
        log_message(RETRO_LOG_WARN, "Lynxplosion: save: %s\n", message);
    }
}

/* A frontend that does not answer GET_SAVE_DIRECTORY, or answers null or
   empty, disables persistence silently. The packaging smoke takes this path. */
static const char *save_directory(void)
{
    const char *directory = NULL;
    if (environment == NULL ||
        !environment(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &directory) ||
        directory == NULL || directory[0] == '\0') {
        return NULL;
    }
    return directory;
}

static void save_flush(void)
{
    uint8_t image[LYNX_SAVE_DATA_MAX];
    if (!save_active || machine == NULL || save_len == 0u) {
        return;
    }
    if (lynx_eeprom_save(machine, save_key, image, save_len) == LYNX_OK) {
        (void)lynx_save_store(&save_state, image, save_len);
    }
}

void retro_unload_game(void)
{
    save_flush();
    lynx_save_close(&save_state);
    memset(save_key, 0, sizeof save_key);
    save_len = 0u;
    save_active = false;
    save_run_count = 0u;
    lynx_machine_deinit(machine);
    free(machine);
    free(content);
    machine = NULL;
    content = NULL;
    content_size = 0;
    clear_presentation();
}

void retro_deinit(void) { retro_unload_game(); }

bool lynxplosion_libretro_identity(lynx_identity *out)
{
    if (machine == NULL || out == NULL) {
        return false;
    }
    return lynx_get_identity(machine, out) == LYNX_OK;
}

/* Dispatch structurally from the bytes, never from the path extension. The
   core loaders own every header, page, size, EEPROM and vector check. */
static lynx_status load_content(lynx_machine *m, const uint8_t *bytes, size_t len)
{
    if (len >= 10u && bytes[0] == 0x80u && bytes[1] == 0x08u &&
        memcmp(bytes + 6u, "BS93", 4u) == 0) {
        return lynx_load_bll(m, bytes, len);
    }
    if (len >= 4u && memcmp(bytes, "LYNX", 4u) == 0) {
        const lynx_status status = lynx_load_lnx(m, bytes, len);
        if (status != LYNX_ERR_LNX_NO_ENTRY) {
            return status;
        }
        return lynx_load_lnx_shim(m, bytes, len);
    }
    return LYNX_ERR_ARGUMENT;
}

static const char *content_format_name(uint32_t format)
{
    switch (format) {
    case LYNX_CONTENT_BS93: return "bll";
    case LYNX_CONTENT_LNX: return "lnx";
    default: return "none";
    }
}

static const char *startup_tier_name(uint32_t tier)
{
    switch (tier) {
    case LYNX_STARTUP_A: return "a";
    case LYNX_STARTUP_CART: return "cart";
    case LYNX_STARTUP_SHIM: return "shim";
    default: return "none";
    }
}

/* The loaders own every header, page, size, EEPROM and vector check. This
   coarse precheck only refuses a size no loader can accept before the adapter
   copies the bytes: lynx_load_bll accepts at most UINT16_MAX bytes and
   lynx_load_lnx at most a 64-byte header plus the 512 KiB cart image. */
static bool content_size_plausible(const uint8_t *bytes, size_t len)
{
    if (len > 64u + 524288u) {
        return false;
    }
    if (len >= 10u && bytes[0] == 0x80u && bytes[1] == 0x08u &&
        memcmp(bytes + 6u, "BS93", 4u) == 0) {
        return len <= UINT16_MAX;
    }
    return true;
}

/* A bounded lowercase [a-z0-9] hint. The raw path is never copied or used as
   a format string. */
static void extension_hint(const char *path, char out[9])
{
    const char *dot = NULL;
    if (path != NULL) {
        for (const char *p = path; *p != '\0'; ++p) {
            if (*p == '.') {
                dot = p;
            }
        }
    }
    size_t n = 0;
    if (dot != NULL) {
        for (const char *p = dot + 1; *p != '\0' && n < 8u; ++p) {
            char c = *p;
            if (c >= 'A' && c <= 'Z') {
                c = (char)(c - 'A' + 'a');
            }
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
                out[n++] = c;
            }
        }
    }
    if (n == 0u) {
        memcpy(out, "none", 5u);
        return;
    }
    out[n] = '\0';
}

static void hex_digest(const uint8_t digest[32], char out[65])
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < 32u; ++i) {
        out[2u * i] = digits[digest[i] >> 4];
        out[2u * i + 1u] = digits[digest[i] & 15u];
    }
    out[64] = '\0';
}

static void log_identity(const lynx_identity *id, const char *path)
{
    if (log_message == NULL) {
        return;
    }
    char extension[9];
    char content_hex[65];
    char payload_hex[65];
    extension_hint(path, extension);
    hex_digest(id->content_sha256, content_hex);
    hex_digest(id->payload_sha256, payload_hex);
    /* Name the matched stage-1 signature so a log records which of the
       accepted profiles the loaded image actually used. */
    const char *signature = "none";
    if (id->shim_signature_profile == LYNX_SHIM_SIGNATURE_PINNED) {
        signature = "pinned";
    } else if (id->shim_signature_profile == LYNX_SHIM_SIGNATURE_CC65_V219) {
        signature = "cc65-v219";
    }
    log_message(RETRO_LOG_INFO,
                "Lynxplosion: content format=%s extension=%s startup=%s "
                "signature=%s content_sha256=%s payload_sha256=%s\n",
                content_format_name(id->content_format), extension,
                startup_tier_name(id->startup_tier), signature, content_hex,
                payload_hex);
}

/* Nine port-0 joypad descriptors matching the read_pad mapping. The table is
   static data; the terminating all-zero row with a NULL description ends it. */
static const struct retro_input_descriptor input_descriptors[] = {
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "D-Pad Up"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "D-Pad Down"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "D-Pad Left"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "D-Pad Right"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "A"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "B"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L, "Option 1"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "Option 2"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Pause"},
    {0, 0, 0, 0, NULL},
};

/* Resolve the identity-and-config-keyed save for the machine just installed.
   Called after retro_unload_game has flushed the old machine and after the new
   machine, content and size are assigned, so the key and the byte-60 config
   come from the new content. A content with no EEPROM (Rock Blaster, every BLL
   demo) and an all-zero payload digest return silently with no log line. */
static void save_open_for_machine(void)
{
    const char *directory = save_directory();
    lynx_identity id;
    uint8_t key[32];
    uint8_t image[LYNX_SAVE_DATA_MAX];
    size_t len = 0u;

    if (directory == NULL || machine == NULL || content == NULL ||
        content_size <= 60u) {
        return;
    }
    if (lynx_get_identity(machine, &id) != LYNX_OK ||
        !lynx_save_payload_digest_usable(id.payload_sha256)) {
        return;
    }
    if (lynx_eeprom_key(machine, key) != LYNX_OK) {
        return;
    }
    if (lynx_eeprom_save(machine, key, image, 128u) == LYNX_OK) {
        len = 128u;
    } else if (lynx_eeprom_save(machine, key, image, 512u) == LYNX_OK) {
        len = 512u;
    } else if (lynx_eeprom_save(machine, key, image, 2048u) == LYNX_OK) {
        len = 2048u;
    }
    if (len == 0u) {
        return;
    }
    (void)lynx_save_open(&save_state, directory, key, content[60u],
                         (uint32_t)len, save_log, NULL);
    /* A refused file keeps the module enabled so the unload flush can replace
       it; a disabled directory does not. */
    save_active = save_state.enabled;
    if (!save_active) {
        return;
    }
    memcpy(save_key, key, sizeof save_key);
    save_len = len;
    save_run_count = 0u;
    /* The device is still idle right after load_content, which is the only
       point where lynx_eeprom_load is accepted. A failed re-apply leaves the
       device zeroed, so persistence is switched off: a later flush must never
       publish those zeros over the good file just read. */
    if (lynx_save_load(&save_state, image, len) == LYNX_SAVE_OK) {
        if (lynx_eeprom_load(machine, key, image, len) != LYNX_OK) {
            save_log(NULL, "loaded save could not be applied");
            lynx_save_close(&save_state);
            save_active = false;
        }
    }
}

bool retro_load_game(const struct retro_game_info *game)
{
    enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
    if (!game || !game->data || !game->size ||
        !content_size_plausible((const uint8_t *)game->data, game->size) ||
        !environment || !environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
        return false;
    }
    /* Advisory: a frontend that refuses the descriptor list still loads. */
    (void)environment(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void *)input_descriptors);

    const size_t size = lynx_machine_size();
    const size_t align = lynx_machine_align();
    const size_t padding = (align - size % align) % align;
    void *storage = aligned_alloc(align, size + padding);
    uint8_t *copy = malloc(game->size);
    if (!storage || !copy) {
        free(storage);
        free(copy);
        return false;
    }
    memcpy(copy, game->data, game->size);

    lynx_config config;
    lynx_machine *loaded = NULL;
    lynx_config_default(&config);
    /* A cartridge .lnx carries a cc65 runtime that programs DISPCTL 0x0D and
       SUZYBUSEN/SPRGO, which VIDEO_POLICY1 refuses by design. The tier-A BLL
       demo keeps its existing VIDEO_POLICY1 behavior, so the policy follows
       the structurally sniffed format, never the path extension. */
    const bool is_lnx = game->size >= 4u && memcmp(copy, "LYNX", 4u) == 0;
    config.timing_policy = is_lnx ? LYNX_TIMING_POLICY_SUZY1
                                  : LYNX_TIMING_POLICY_VIDEO_POLICY1;
    /* The pinned cc65 stage-1 plaintext initializes SERCTL ($FD8C) before it
       reaches the cart, so the opt-in UART must be present or a real .lnx
       stops with LYNX_STOP_UNAVAILABLE. The feature is additive; the adapter
       exposes no UART observation. */
    const lynx_machine_options options = {
        .struct_size = sizeof options,
        .flags = LYNX_MACHINE_UART,
    };
    if (lynx_machine_init_ex(storage, size, &config, &options, &loaded) != LYNX_OK ||
        load_content(loaded, copy, game->size) != LYNX_OK) {
        lynx_machine_deinit(loaded);
        free(storage);
        free(copy);
        return false;
    }
    retro_unload_game();
    machine = loaded;
    content = copy;
    content_size = game->size;
    save_open_for_machine();
    lynx_identity id;
    if (lynx_get_identity(machine, &id) == LYNX_OK) {
        log_identity(&id, game->path);
    }
    return true;
}

void retro_reset(void)
{
    if (machine) {
        uint8_t image[LYNX_SAVE_DATA_MAX];
        bool have = false;

        /* lynx_reset calls machine_setup, which memsets the whole machine
           including the EEPROM. Capture and store the current image first, so
           bytes written since the last periodic flush survive. */
        if (save_active &&
            lynx_eeprom_save(machine, save_key, image, save_len) == LYNX_OK) {
            (void)lynx_save_store(&save_state, image, save_len);
            have = true;
        }
        clear_presentation();
        guest_stopped = lynx_reset(machine) != LYNX_OK ||
                        load_content(machine, content, content_size) != LYNX_OK;
        /* The device is idle again after load_content; re-apply the bytes the
           reset erased. A failed reset leaves the guest stopped and does not
           re-apply. A failed re-apply leaves the device zeroed, so stop
           persisting rather than let a later flush overwrite the good file. */
        if (!guest_stopped && have) {
            if (lynx_eeprom_load(machine, save_key, image, save_len) != LYNX_OK) {
                save_log(NULL, "loaded save could not be applied");
                lynx_save_close(&save_state);
                save_active = false;
            }
        }
    }
}

void retro_set_controller_port_device(unsigned port, unsigned device)
{
    if (port == 0) {
        joypad_enabled = (device & RETRO_DEVICE_MASK) == RETRO_DEVICE_JOYPAD;
    }
}

static uint32_t read_pad(void)
{
    static const struct { unsigned id; uint32_t mask; } buttons[] = {
        {RETRO_DEVICE_ID_JOYPAD_UP, LYNX_INPUT_UP},
        {RETRO_DEVICE_ID_JOYPAD_DOWN, LYNX_INPUT_DOWN},
        {RETRO_DEVICE_ID_JOYPAD_LEFT, LYNX_INPUT_LEFT},
        {RETRO_DEVICE_ID_JOYPAD_RIGHT, LYNX_INPUT_RIGHT},
        {RETRO_DEVICE_ID_JOYPAD_A, LYNX_INPUT_A},
        {RETRO_DEVICE_ID_JOYPAD_B, LYNX_INPUT_B},
        {RETRO_DEVICE_ID_JOYPAD_L, LYNX_INPUT_OPTION1},
        {RETRO_DEVICE_ID_JOYPAD_R, LYNX_INPUT_OPTION2},
        {RETRO_DEVICE_ID_JOYPAD_START, LYNX_INPUT_PAUSE},
    };
    uint32_t pressed = 0;
    if (joypad_enabled && input_state) {
        for (size_t i = 0; i < sizeof buttons / sizeof buttons[0]; ++i) {
            if (input_state(0, RETRO_DEVICE_JOYPAD, 0, buttons[i].id)) {
                pressed |= buttons[i].mask;
            }
        }
    }
    return pressed;
}

static void present_frame(uint32_t rows)
{
    if (rows == 0) {
        return;
    }
    memset(pixels, 0, sizeof pixels);
    for (size_t y = 0; y < rows; ++y) {
        const uint8_t *line = pens + y * LYNX_FRAME_ROW_BYTES;
        const uint8_t *palette = palettes + y * 32;
        for (size_t x = 0; x < LYNX_FRAME_WIDTH; ++x) {
            const uint8_t pair = line[x / 2];
            const unsigned pen = x % 2 ? pair & 15u : pair >> 4;
            const unsigned br = palette[16 + pen];
            const uint32_t r = (br & 15u) * 17u;
            const uint32_t g = (palette[pen] & 15u) * 17u;
            const uint32_t b = (br >> 4) * 17u;
            pixels[y][x] = (r << 16) | (g << 8) | b;
        }
    }
}

static void send_pcm(size_t count)
{
    if (audio_batch && count) {
        int16_t stereo[2 * PCM_CAPACITY];
        for (size_t i = 0; i < count; ++i) {
            stereo[2 * i] = pcm[i].left;
            stereo[2 * i + 1] = pcm[i].right;
        }
        audio_batch(stereo, count);
    } else if (audio_sample) {
        for (size_t i = 0; i < count; ++i) {
            audio_sample(pcm[i].left, pcm[i].right);
        }
    }
}

static void run_guest(void)
{
    if (lynx_set_input(machine, read_pad()) != LYNX_OK) {
        guest_stopped = true;
        return;
    }

    /* Keep presentation at 60 Hz and advance exactly 16 million guest ticks
       per 60 calls. Guest-generated frames keep their own cadence. */
    const unsigned tick_numerator = MASTER_HZ + clock_remainder;
    uint64_t remaining = tick_numerator / FRONTEND_FPS;
    clock_remainder = tick_numerator % FRONTEND_FPS;

    for (unsigned i = 0; remaining && i < MAX_ADVANCES; ++i) {
        lynx_av_result result = {.struct_size = sizeof result};
        if (lynx_advance_av(machine, remaining, &av, &result) != LYNX_OK) {
            break;
        }
        send_pcm(result.pcm_count);
        remaining -= result.ticks_consumed;
        switch (result.stop) {
        case LYNX_STOP_FRAME:
            present_frame(result.row_count);
            continue;
        case LYNX_STOP_OUTPUT:
            if (result.ticks_consumed || result.event_count || result.pcm_count) {
                continue;
            }
            break;
        case LYNX_STOP_BUDGET:
            /* At the guest-time limit the core returns BUDGET with no
               progress; let the post-loop check mark the guest stopped and
               warn. A budget stop that consumed ticks simply ends this
               frame's advance. */
            if (result.ticks_consumed == 0u) {
                break;
            }
            return;
        default:
            break;
        }
        break;
    }
    if (remaining) {
        guest_stopped = true;
        if (log_message) {
            log_message(RETRO_LOG_WARN, "Lynxplosion: guest stopped before the next frontend frame\n");
        }
    }
}

void retro_run(void)
{
    if (input_poll) {
        input_poll();
    }
    if (machine && !guest_stopped) {
        run_guest();
    }
    /* Flush after run_guest so this frame's guest writes are included. */
    if (save_active && machine != NULL) {
        ++save_run_count;
        if (save_run_count >= 300u) {
            save_run_count = 0u;
            save_flush();
        }
    }
    if (video_refresh) {
        video_refresh(pixels, LYNX_FRAME_WIDTH, LYNX_FRAME_MAX_ROWS, sizeof pixels[0]);
    }
}

unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }

/* Save states are the existing versioned snapshot (format 11 for a cartridge
   machine). No adapter-owned format, label or buffer is introduced: the core
   validates the header, build id, identity and payload SHA before it applies,
   so a cross-build blob is refused and leaves the machine byte-identical. */
size_t retro_serialize_size(void)
{
    size_t size = 0;
    if (machine == NULL || lynx_snapshot_size(machine, &size) != LYNX_OK) {
        return 0;
    }
    return size;
}

bool retro_serialize(void *data, size_t len)
{
    if (machine == NULL || data == NULL || len < retro_serialize_size()) {
        return false;
    }
    size_t written = 0;
    return lynx_snapshot_save(machine, (uint8_t *)data, len, &written) == LYNX_OK;
}

bool retro_unserialize(const void *data, size_t len)
{
    if (machine == NULL || data == NULL) {
        return false;
    }
    if (lynx_snapshot_restore(machine, (const uint8_t *)data, len) != LYNX_OK) {
        return false;
    }
    /* A successful restore replaces the machine state the adapter's stop
       latch described. Leave the presented frame and clock remainder alone:
       they belong to the host presentation cadence, not the snapshot. */
    guest_stopped = false;
    /* A restored EEPROM image is compared with the last bytes on disk and
       published when it differs. */
    save_flush();
    return true;
}
void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned index, bool enabled, const char *code)
{
    (void)index;
    (void)enabled;
    (void)code;
}
bool retro_load_game_special(unsigned type, const struct retro_game_info *games, size_t count)
{
    (void)type;
    (void)games;
    (void)count;
    return false;
}
void *retro_get_memory_data(unsigned id) { (void)id; return NULL; }
size_t retro_get_memory_size(unsigned id) { (void)id; return 0; }
